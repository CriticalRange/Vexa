"""Resume a manifest-verified Epic PC installation into VEXA over ADB sync.

No account credentials are copied. The Epic payload must match the exported
manifest; VEXA's Epic library performs its normal import after this completes.
At most one shared staging file and one private partial file exist at a time.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shlex
import subprocess
import time

PACKAGE = 'com.critical.vexaemulator'


def digest_file(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha1').hexdigest()


def validate_plan(plan):
    key = 'epic-' + hashlib.sha256(plan['app_name'].encode()).hexdigest()[:32]
    if plan['game_key'] != key:
        raise ValueError('Epic identity mismatch')
    if not plan.get('files'):
        raise ValueError('Empty manifest file list')
    seen = set()
    for entry in plan['files']:
        name = entry['path']
        path = PurePosixPath(name)
        if (not name or not path.parts or path.as_posix() != name or path.is_absolute() or
                '.' in path.parts or '..' in path.parts or '\\' in name or
                any(ord(c) < 32 for c in name) or path.parts[0] in {'.egstore', '.vexa-transfer-partial'} or
                any(part.startswith('.vexa-socket-partial') for part in path.parts) or
                entry.get('symlink') or name in seen):
            raise ValueError('Unsupported or unsafe manifest path')
        if entry['size'] < 0 or len(entry['sha1']) != 40 or any(c not in '0123456789abcdef' for c in entry['sha1']):
            raise ValueError('Invalid manifest file checksum')
        seen.add(name)
    if sum(f['size'] for f in plan['files']) != plan['installed_bytes']:
        raise ValueError('Manifest size mismatch')
    return key


class Transfer:
    def __init__(self, plan, serial, report_dir):
        self.plan = plan
        self.serial = serial
        self.directory = Path(report_dir)
        self.directory.mkdir(parents=True, exist_ok=True)
        self.key = validate_plan(plan)
        self.source = Path(plan['source']).resolve()
        self.base = f'/data/user/0/{PACKAGE}/files/guests/{self.key}'
        self.stage_dir = f'/data/local/tmp/vexa-epic-transfer-{self.key[5:17]}'
        self.stage = self.stage_dir + '/payload.partial'
        self.started = time.monotonic()
        self.bytes_done = 0
        self.completed = []
        self.last_timings = {}

    def adb(self, args, timeout=3600):
        result = subprocess.run(['adb', '-s', self.serial, *args], capture_output=True, timeout=timeout)
        if result.returncode:
            raise RuntimeError(result.stderr.decode(errors='replace')[:400] or 'ADB operation failed')
        return result.stdout

    def shell(self, args, app=False, timeout=180):
        if app:
            args = ['run-as', PACKAGE, *args]
        return self.adb(['shell', shlex.join(args)], timeout)

    def status(self, phase, **fields):
        state = {'phase': phase, 'game_key': self.key, 'bytes_done': self.bytes_done,
                 'total_bytes': self.plan['installed_bytes'], 'files_done': len(self.completed),
                 'total_files': len(self.plan['files']), 'seconds': round(time.monotonic()-self.started, 1), **fields}
        tmp = self.directory / 'transfer-status.tmp'
        tmp.write_text(json.dumps(state, indent=2))
        tmp.replace(self.directory / 'transfer-status.json')

    def source_file(self, entry):
        path = (self.source / entry['path']).resolve()
        if self.source not in path.parents:
            raise ValueError('Source file escapes installation directory')
        return path

    def source_ready(self):
        for entry in self.plan['files']:
            path = self.source_file(entry)
            if not path.is_file() or path.stat().st_size != entry['size']:
                return False
        return True

    def initialize(self):
        self.status('preparing device and checking resume state')
        self.shell(['mkdir', '-p', self.base], app=True)
        if self.shell(['realpath', self.base], app=True).decode().strip() != self.base:
            raise ValueError('Unexpected VEXA installation root')
        self.shell(['mkdir', '-p', self.stage_dir])
        if self.shell(['realpath', self.stage_dir]).decode().strip() != self.stage_dir:
            raise ValueError('Unexpected staging root')
        # Only this transfer's two incomplete buffers are discarded on resume.
        self.shell(['rm', '-f', '--', self.stage])
        self.shell(['rm', '-f', '--', self.base + '/.vexa-transfer-partial'], app=True)
        # Current target files reduce the additional space required on a resumed transfer.
        existing = 0
        present = set(filter(None, self.shell(['find', self.base, '-type', 'f', '-print0'], app=True).decode().split('\0')))
        for entry in self.plan['files']:
            path = self.base + '/' + entry['path']
            if path not in present:
                continue
            result = subprocess.run(['adb', '-s', self.serial, 'shell',
                                     shlex.join(['run-as', PACKAGE, 'stat', '-c', '%s', path])], capture_output=True)
            if result.returncode == 0:
                existing += min(int(result.stdout), entry['size'])
        free = int(self.shell(['df', '-k', '/data']).decode().splitlines()[-1].split()[3]) * 1024
        reserve = 8 * 1024**3
        largest = max((f['size'] for f in self.plan['files']), default=0)
        if free < self.plan['installed_bytes'] - existing + 2 * largest + reserve:
            raise RuntimeError('Insufficient storage for payload, bounded staging and free-space reserve')

    def transfer_one(self, entry):
        source = self.source_file(entry)
        destination = self.base + '/' + entry['path']
        parent = str(PurePosixPath(destination).parent)
        partial = self.base + '/.vexa-transfer-partial'
        self.shell(['mkdir', '-p', parent], app=True)
        if self.shell(['realpath', parent], app=True).decode().strip() != parent:
            raise ValueError('Destination parent contains an unexpected symlink')
        self.status('checking existing device file', current_file=entry['path'])
        result = subprocess.run(['adb', '-s', self.serial, 'shell',
                                 shlex.join(['run-as', PACKAGE, 'sha1sum', destination])], capture_output=True)
        if result.returncode == 0 and result.stdout.decode(errors='replace').split()[:1] == [entry['sha1']]:
            return 'already_verified'
        self.status('checking source checksum', current_file=entry['path'])
        timings = {}
        phase_started = time.monotonic()
        before = source.stat()
        if before.st_size != entry['size'] or digest_file(source) != entry['sha1']:
            raise RuntimeError('PC payload does not match manifest; finish or verify Epic download before retrying')
        timings['source_checksum_seconds'] = time.monotonic() - phase_started
        self.status('copying through ADB sync', current_file=entry['path'], current_file_bytes=entry['size'])
        # -Z avoids recompressing GTA's already compressed archives.
        phase_started = time.monotonic()
        self.adb(['push', '-Z', str(source), self.stage])
        timings['adb_push_seconds'] = time.monotonic() - phase_started
        after = source.stat()
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            raise RuntimeError('PC source changed during transfer; final file was not committed')
        self.status('placing and verifying private file', current_file=entry['path'])
        # The pipe is required: run-as cannot inherit an external-storage output FD.
        script = ('set -o pipefail; cat ' + shlex.quote(self.stage) + ' | run-as ' + PACKAGE +
                  ' tee ' + shlex.quote(partial) + ' > /dev/null')
        phase_started = time.monotonic()
        self.adb(['shell', script])
        timings['private_copy_seconds'] = time.monotonic() - phase_started
        phase_started = time.monotonic()
        if self.shell(['sha1sum', partial], app=True).decode(errors='replace').split()[:1] != [entry['sha1']]:
            raise RuntimeError('Device checksum mismatch; partial file retained for diagnosis')
        timings['device_checksum_seconds'] = time.monotonic() - phase_started
        self.shell(['chmod', '644', partial], app=True)
        self.shell(['mv', '--', partial, destination], app=True)
        self.shell(['rm', '-f', '--', self.stage])
        self.last_timings = timings
        return 'copied_and_verified'

    def run(self, wait=False):
        while not self.source_ready():
            self.status('waiting for complete Epic payload')
            if not wait:
                raise RuntimeError('Epic download is still incomplete; use --wait or retry after completion')
            time.sleep(10)
        self.initialize()
        for entry in sorted(self.plan['files'], key=lambda f: f['size'], reverse=True):
            outcome = self.transfer_one(entry)
            self.bytes_done += entry['size']
            self.completed.append({'path': entry['path'], 'sha1': entry['sha1'], 'size': entry['size'], 'outcome': outcome})
            print(json.dumps({'file': entry['path'], 'outcome': outcome,
                              'verified_bytes': self.bytes_done, 'total_bytes': self.plan['installed_bytes']}), flush=True)
            self.status('file verified')
        self.shell(['rmdir', self.stage_dir])
        report = {'verified': True, 'ready_for_epic_import': True, 'game_key': self.key,
                  'destination': self.base, 'app_name': self.plan['app_name'],
                  'build_version': self.plan['build_version'], 'files': self.completed,
                  'file_bytes': self.bytes_done, 'seconds': round(time.monotonic()-self.started, 1)}
        (self.directory / 'TRANSFER-VERIFIED.json').write_text(json.dumps(report, indent=2))
        self.status('complete - ready for Epic import')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plan', required=True, type=Path)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--wait', action='store_true', help='Wait for the Epic payload to finish on PC')
    args = parser.parse_args()
    plan = json.loads(args.plan.read_text())
    transfer = Transfer(plan, args.serial, args.plan.parent)
    try:
        transfer.run(wait=args.wait)
    except BaseException as error:
        transfer.status('interrupted - resume with the same plan', error=str(error))
        raise


if __name__ == '__main__':
    main()
