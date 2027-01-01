"""Stage paired GL thunks, record exact provenance and audit Wine exports.

Use --require-complete to reject a candidate that lacks any Wine GL 1.1 export.
No asset is modified until every input ELF and both guest symbol tables pass
validation. A partial candidate is explicitly labelled in the audit manifest.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'guest-tests/graphics'))
from runtime_copy import copy_payload


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'third_party/FEX/build-android-arm64-ninja')
    parser.add_argument('--nm', required=True)
    parser.add_argument('--require-complete', action='store_true')
    args = parser.parse_args()
    runtime = ROOT / 'app/src/main/assets/runtime'
    required = (ROOT / 'guest-tests/compat/wine_gl11_required.txt').read_text().splitlines()
    if len(required) != 336 or len(set(required)) != 336:
        raise SystemExit('Invalid Wine symbol inventory')
    plan = [
        ('Guest/libGL-guest.so', 'guest/libGL-guest.so', 2, 62),
        ('Guest_32/libGL-guest.so', 'guest_32/libGL-guest.so', 1, 3),
        ('HostLibs_64/libGL-host.so', 'host/libGL-host.so', 2, 183),
        ('HostLibs_32/libGL-host.so', 'host_32/libGL-host.so', 2, 183),
    ]
    records = []
    for source, target, bits, machine in plan:
        src = args.build / source
        with src.open('rb') as stream:
            elf = stream.read(20)
        if len(elf) != 20 or elf[:6] != b'\x7fELF' + bytes([bits, 1]) or struct.unpack_from('<H', elf, 18)[0] != machine:
            raise SystemExit(f'Wrong ELF architecture: {src}')
        record = {'file': target, 'sha256': sha(src)}
        if target.startswith('guest'):
            output = subprocess.check_output([args.nm, '-D', '--defined-only', str(src)], text=True)
            exports = {line.split()[-1].split('@')[0] for line in output.splitlines() if line.split()}
            undefined = subprocess.check_output([args.nm, '-D', '--undefined-only', str(src)], text=True)
            # An anonymous-namespace declaration shadowing a real C export can
            # link into a shared library yet make dlopen(RTLD_NOW) fail on-device.
            unresolved_local = [line.split()[-1] for line in undefined.splitlines()
                                if line.split() and '_GLOBAL__N_' in line.split()[-1]]
            if unresolved_local:
                raise SystemExit(f'{target}: unresolved local symbols {unresolved_local}; assets not modified')
            if 'fmod@GLIBC_2.38' in undefined:
                raise SystemExit(f'{target}: fmod requires GLIBC_2.38, unavailable in Proton rootfs; assets not modified')
            record['missing'] = [name for name in required if name not in exports]
            record['exported'] = len(required) - len(record['missing'])
            if args.require_complete and record['missing']:
                raise SystemExit(f'{target}: {record["exported"]}/336; assets not modified')
        records.append(record)
    fex = args.build.parent
    revision = subprocess.check_output(['git', '-C', str(fex), 'rev-parse', 'HEAD'], text=True).strip()
    # Preserve the previous payload for an explicit rollback without touching git changes.
    backup = ROOT / 'build/gl-runtime-backup'
    for source, target, _, _ in plan:
        destination = runtime / 'thunks' / target
        if destination.exists():
            saved = backup / (sha(destination) + '-' + target.replace('/', '_'))
            saved.parent.mkdir(parents=True, exist_ok=True)
            if not saved.exists():
                shutil.copy2(destination, saved)
        destination.parent.mkdir(parents=True, exist_ok=True)
        copy_payload(args.build / source, destination)
    report = {'fexRevision': revision, 'fexWorkingTreeDirty': bool(subprocess.check_output(
        ['git', '-C', str(fex), 'status', '--porcelain'], text=True)),
        'wineGl11ExportsComplete': all(not item.get('missing') for item in records),
        'deviceValidated': False, 'files': records}
    (runtime / 'gl-runtime-audit.json').write_text(json.dumps(report, indent=2) + '\n')
    digest = hashlib.sha256()
    for path in sorted(runtime.rglob('*')):
        if not path.is_file() or path == runtime / 'STAMP':
            continue
        digest.update(path.relative_to(runtime).as_posix().encode())
        with path.open('rb') as stream:
            while chunk := stream.read(1024 * 1024):
                digest.update(chunk)
    (runtime / 'STAMP').write_text(f'vexa-graphics-1:{digest.hexdigest()[:16]}\n')
    for record in records:
        print(record['file'], record.get('exported', 'host'), record['sha256'])
    print('Wine GL 1.1 exports complete:', report['wineGl11ExportsComplete'])


if __name__ == '__main__':
    main()
