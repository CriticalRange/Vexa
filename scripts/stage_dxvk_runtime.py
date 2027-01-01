"""Stage the DXVK built by build_dxvk_all.py for arm64ec, x86_64 and i386.

  python scripts/build_dxvk_all.py
  python scripts/stage_dxvk_runtime.py

Copies all five DLLs of each architecture to app/src/main/assets/compat/dxvk/<arch>
and records the hashes of the payload and of every changed DXVK source file. Nothing
is written unless all builds are complete and come from the current source.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

ROOT = Path(__file__).resolve().parent.parent
DESTINATION = ROOT / 'app/src/main/assets/compat/dxvk'
PATCH = ROOT / 'scripts/patches/dxvk-vexa.patch'
DLLS = ('d3d8.dll', 'd3d9.dll', 'd3d10core.dll', 'd3d11.dll', 'dxgi.dll')
# ARM64EC libraries claim to be x86-64. Only their load configuration tells them apart.
MACHINES = {'arm64ec': 0x8664, 'x86_64': 0x8664, 'i386': 0x14c}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def git(source, *arguments):
    return subprocess.run(['git', '-C', str(source), *arguments], capture_output=True, check=True).stdout


def is_arm64ec(data, pe):
    """Whether the load configuration points to ARM64EC metadata."""
    optional = pe + 24
    sections = [struct.unpack_from('<8sIIII', data, optional + struct.unpack_from('<H', data, pe + 20)[0] + 40 * i)
                for i in range(struct.unpack_from('<H', data, pe + 6)[0])]
    config = struct.unpack_from('<I', data, optional + 112 + 8 * 10)[0]
    for _, size, address, raw_size, raw in sections:
        if config and address <= config < address + max(size, raw_size):
            offset = raw + config - address
            return struct.unpack_from('<I', data, offset)[0] >= 208 and struct.unpack_from('<Q', data, offset + 200)[0] != 0
    return False


def check(path, arch):
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 60)[0] if len(data) > 64 and data[:2] == b'MZ' else len(data)
    if pe > len(data) - 26 or data[pe:pe + 4] != b'PE\0\0':
        raise SystemExit(f'Not a PE library: {path}')
    if struct.unpack_from('<H', data, pe + 4)[0] != MACHINES[arch] or (arch != 'i386' and is_arm64ec(data, pe) != (arch == 'arm64ec')):
        raise SystemExit(f'Not built for {arch}: {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source', type=Path, default=ROOT / 'third_party/dxvk')
    parser.add_argument('--builds', type=Path, default=ROOT / 'build', help='the --out of build_dxvk_all.py')
    parser.add_argument('--prefix', default='dxvk-', help='the --prefix of build_dxvk_all.py')
    args = parser.parse_args()
    source = args.source.resolve()

    changed = git(source, 'diff', 'HEAD', '--name-only').decode().splitlines()
    added = git(source, 'ls-files', '--others', '--exclude-standard', 'src', 'tests').decode().splitlines()
    files = sorted({name for name in changed + added if (source / name).is_file()})
    newest = max((source / name).stat().st_mtime for name in files if name.startswith('src/'))

    builds = {arch: args.builds.resolve() / f'{args.prefix}{arch}' for arch in MACHINES}
    for arch, build in builds.items():
        for name in DLLS:
            path = build / 'bin' / name
            if not path.is_file():
                raise SystemExit(f'Missing {path}, run build_dxvk_all.py first')
            check(path, arch)
        if (build / 'build-info.json').stat().st_mtime < newest:
            raise SystemExit(f'The {arch} build is older than the source, run build_dxvk_all.py again')

    commit = git(source, 'rev-parse', 'HEAD').decode().strip()
    hashes = {name: sha(source / name) for name in files}
    for arch, build in builds.items():
        target = DESTINATION / arch
        target.mkdir(parents=True, exist_ok=True)
        for name in DLLS:
            shutil.copyfile(build / 'bin' / name, target / name)
        report = {'architecture': arch, 'source': 'third_party/dxvk', 'commit': commit, 'sourceFilesSha256': hashes,
                  'build': json.loads((build / 'build-info.json').read_text(encoding='utf-8')),
                  'files': {name: sha(target / name) for name in DLLS}}
        (target / 'provenance.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8', newline='\n')
        for name, value in report['files'].items():
            print(f'{arch}/{name} {value}')

    # Older versions had one file for the i386 pair here
    (DESTINATION / 'provenance.json').unlink(missing_ok=True)

    # The complete change against the upstream commit, new files included
    patch = git(source, 'diff', 'HEAD', '--binary')
    for name in added:
        result = subprocess.run(['git', '-C', str(source), 'diff', '--no-index', '--binary', '--', '/dev/null', name], capture_output=True)
        patch += result.stdout
    PATCH.write_bytes(patch)
    print(f'{PATCH} {sha(PATCH)} (applies to {commit})')


if __name__ == '__main__':
    main()
