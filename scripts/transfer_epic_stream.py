"""Direct, checksummed VEXA transfer through a local authenticated ADB forward.

Payload bytes go straight to the app-private file and are hashed while written.
Only the manifest-verified final file is atomically committed. No Wi-Fi is used.
"""
import argparse
import hashlib
import json
import secrets
import shlex
import socket
import subprocess
import time
from pathlib import Path
from transfer_epic_install import Transfer, validate_plan


def put_helper(transfer, binary):
    temporary = '/data/local/tmp/vexa-epic-native-receiver'
    with binary.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    target = '/data/user/0/com.critical.vexaemulator/files/epic/transfer/receiver-' + digest[:16]
    transfer.shell(['mkdir','-p',str(Path(target).parent).replace('\\','/')], app=True)
    existing = subprocess.run(['adb','-s',transfer.serial,'shell',
                              shlex.join(['run-as','com.critical.vexaemulator','sha256sum',target])],capture_output=True)
    if existing.returncode == 0 and existing.stdout.decode(errors='replace').split()[:1] == [digest]:
        transfer.shell(['chmod','700',target], app=True)
        return target
    transfer.adb(['push','-Z',str(binary),temporary])
    try:
        command = ('set -o pipefail; cat ' + shlex.quote(temporary) +
                   ' | run-as com.critical.vexaemulator tee ' + shlex.quote(target) + ' > /dev/null')
        transfer.adb(['shell', command])
        if transfer.shell(['sha256sum',target], app=True).decode(errors='replace').split()[:1] != [digest]:
            raise RuntimeError('Native receiver checksum mismatch on device')
        transfer.shell(['chmod','700',target], app=True)
    finally:
        transfer.shell(['rm','-f','--',temporary])
    return target


class StreamTransfer:
    def __init__(self, plan, serial, directory, binary):
        validate_plan(plan)
        self.transfer = Transfer(plan, serial, directory)
        self.binary = Path(binary)
        self.server = None
        self.port = None
        self.connection = None
        self.reader = None

    def start(self):
        t = self.transfer
        t.status('preparing direct USB receiver')
        t.initialize()
        executable = put_helper(t, self.binary)
        name = 'vexa-epic-' + secrets.token_hex(16)
        token = secrets.token_hex(32)
        args = ['run-as','com.critical.vexaemulator',executable,name,token,t.base]
        with (t.directory/'native-receiver.stderr').open('wb') as errors:
            self.server = subprocess.Popen(['adb','-s',t.serial,'shell',shlex.join(args)],
                                           stdout=subprocess.PIPE,stderr=errors)
        if self.server.stdout.readline().strip() != b'READY':
            raise RuntimeError('Native private receiver did not start')
        self.port = int(t.adb(['forward','tcp:0','localabstract:'+name]).strip())
        self.connection = socket.create_connection(('127.0.0.1',self.port), timeout=120)
        self.connection.setsockopt(socket.SOL_SOCKET,socket.SO_SNDBUF,4*1024**2)
        self.reader = self.connection.makefile('rb')
        self.connection.sendall(('AUTH '+token+'\n').encode())
        if self.read_line() != 'READY':
            raise RuntimeError('Native receiver authentication failed')

    def read_line(self):
        value = self.reader.readline(4096)
        if not value.endswith(b'\n'):
            raise RuntimeError('USB receiver connection closed')
        return value.decode().strip()

    def one(self, entry):
        t = self.transfer
        source = t.source_file(entry)
        before = source.stat()
        if before.st_size != entry['size']:
            raise RuntimeError('PC source size changed')
        t.status('checking existing device file', current_file=entry['path'])
        header = f"PUT {entry['size']} {entry['sha1']} {entry['path']}\n"
        self.connection.sendall(header.encode())
        response = self.read_line()
        if response == 'HAVE':
            return 'already_verified'
        if response != 'SEND':
            raise RuntimeError('Receiver refused payload')
        sent = 0; last = 0; started = time.monotonic()
        with source.open('rb') as input:
            while sent < entry['size']:
                block = input.read(min(1024**2,entry['size']-sent))
                if not block:
                    raise RuntimeError('PC source truncated during transfer')
                self.connection.sendall(block)
                sent += len(block)
                now = time.monotonic()
                if now-last >= 1:
                    t.status('streaming directly over USB',current_file=entry['path'],
                             current_file_bytes=entry['size'],current_file_bytes_sent=sent,
                             current_mib_per_second=round(sent/max(now-started, 1e-6)/1024**2,2))
                    last = now
        t.status('finishing checksum and atomic commit',current_file=entry['path'])
        if self.read_line() != 'OK':
            raise RuntimeError('Receiver checksum or commit failed')
        after = source.stat()
        if (before.st_size,before.st_mtime_ns)!=(after.st_size,after.st_mtime_ns):
            raise RuntimeError('PC source changed; retry to revalidate')
        return 'copied_and_verified'

    def close(self):
        if self.reader:
            self.reader.close()
        if self.connection:
            self.connection.close()
        if self.port:
            try: self.transfer.adb(['forward','--remove','tcp:'+str(self.port)],timeout=10)
            except Exception: pass
        if self.server:
            if self.server.stdout:
                self.server.stdout.close()
            try: self.server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.server.terminate()
                try: self.server.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.server.kill()
                    self.server.wait(timeout=5)

    def run(self):
        t = self.transfer
        if not t.source_ready():
            raise RuntimeError('Epic PC download is incomplete')
        try:
            self.start()
            for entry in sorted(t.plan['files'],key=lambda f:f['size'],reverse=not t.plan.get('ascending',False)):
                outcome = self.one(entry)
                t.bytes_done += entry['size']
                t.completed.append({'path':entry['path'],'sha1':entry['sha1'],
                                    'size':entry['size'],'outcome':outcome})
                t.status('file verified')
                print(json.dumps({'file':entry['path'],'outcome':outcome,
                                  'verified_bytes':t.bytes_done,'total_bytes':t.plan['installed_bytes']}),flush=True)
            self.connection.sendall(b'DONE\n')
            if self.read_line() != 'BYE':
                raise RuntimeError('Receiver did not finish cleanly')
            t.shell(['rmdir', t.stage_dir])
            report = {'verified':True,'ready_for_epic_import':True,'transport':'direct USB ADB forward',
                      'destination':t.base,'game_key':t.key,'app_name':t.plan['app_name'],
                      'build_version':t.plan['build_version'],'files':t.completed,
                      'file_bytes':t.bytes_done,'seconds':round(time.monotonic()-t.started,2)}
            (t.directory/'TRANSFER-VERIFIED.json').write_text(json.dumps(report,indent=2))
            t.status('complete - ready for Epic import')
        except BaseException as error:
            t.status('interrupted - resume with same plan',error=str(error))
            raise
        finally:
            self.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plan',required=True,type=Path)
    parser.add_argument('--serial',required=True)
    parser.add_argument('--receiver',required=True,type=Path)
    args = parser.parse_args()
    StreamTransfer(json.loads(args.plan.read_text()),args.serial,args.plan.parent,args.receiver).run()
