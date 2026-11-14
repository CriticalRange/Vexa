"""Stage the locally built i386 DXVK pair with source and payload provenance.

Build with the recorded Meson cross file first, then run:
  python scripts/stage_dxvk_runtime.py --source ../dxvk --build build/dxvk-vexa32
Only the validated Tomb Raider PE32 profile installs this pair into its game folder.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

ROOT = Path(__file__).resolve().parent.parent


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT.parent / 'dxvk')
    parser.add_argument('--build', type=Path, default=ROOT / 'build/dxvk-vexa32')
    args = parser.parse_args()
    source, build = args.source.resolve(), args.build.resolve()
    destination = ROOT / 'app/src/main/assets/compat/dxvk/i386'
    pairs = [(build / 'src/d3d11/d3d11.dll', 'd3d11.dll'),
             (build / 'src/dxgi/dxgi.dll', 'dxgi.dll')]
    # Validate both before changing either packaged payload.
    for path, name in pairs:
        data = path.read_bytes()
        if len(data) < 64 or data[:2] != b'MZ':
            raise ValueError(f'Not a PE library: {path}')
        offset = struct.unpack_from('<I', data, 60)[0]
        if offset > len(data) - 26 or data[offset:offset+4] != b'PE\0\0' or struct.unpack_from('<H', data, offset+4)[0] != 0x14c or struct.unpack_from('<H', data, offset+24)[0] != 0x10b:
            raise ValueError(f'Not an i386 PE32 library: {path}')
    changed = subprocess.check_output(['git', '-C', str(source), 'diff', '--name-only'], text=True).splitlines()
    added = subprocess.check_output(['git', '-C', str(source), 'ls-files', '--others', '--exclude-standard', 'src'], text=True).splitlines()
    hashes = {name: sha(source / name) for name in sorted(set(changed + added)) if (source / name).is_file()}
    destination.mkdir(parents=True, exist_ok=True)
    records = []
    for path, name in pairs:
        shutil.copy2(path, destination / name)
        records.append({'name': name, 'sha256': sha(destination / name)})
    report = {'source': '../dxvk',
              'commit': subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip(),
              'dirty': bool(hashes), 'sourceFilesSha256': hashes,
              'scope': 'Tomb Raider PE32, native Vulkan, no renderer substitution', 'files': records}
    (destination.parent / 'provenance.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    for record in records:
        print(record['name'], record['sha256'])


if __name__ == '__main__':
    main()
