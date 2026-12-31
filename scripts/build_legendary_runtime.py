"""Package the pinned Linux guest backend; never install into the host Python."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    lock = json.loads((ROOT / 'scripts/legendary.lock.json').read_text())
    source = ROOT / 'build/legendary-source'
    if not (source / '.git').is_dir():
        subprocess.run(['git', 'clone', lock['repository'], str(source)], check=True)
    subprocess.run(['git', '-C', str(source), 'checkout', '--detach', lock['commit']], check=True)
    target = ROOT / 'build/legendary-linux-deps'
    subprocess.run([sys.executable, '-m', 'pip', 'install', '--upgrade', '--no-compile',
                    '--target', str(target), '--platform', lock['platform'],
                    '--python-version', '3.11', '--implementation', 'cp', '--abi', 'cp311',
                    '--only-binary=:all:', *lock['dependencies']], check=True)
    wheel_dir = ROOT / 'build/legendary-wheels'
    subprocess.run([sys.executable, '-m', 'pip', 'wheel', '--no-deps', '--wheel-dir', str(wheel_dir), str(source)], check=True)
    wheel = next(wheel_dir.glob('legendary_gl-' + lock['version'] + '-*.whl'))
    output = ROOT / 'app/src/main/assets/compat/legendary-runtime.zip'
    with zipfile.ZipFile(output, 'w', zipfile.ZIP_DEFLATED) as archive:
        for base, prefix in [(target, '')]:
            for path in sorted(base.rglob('*')):
                if path.is_file() and '__pycache__' not in path.parts and path.suffix != '.pyc':
                    archive.write(path, prefix + path.relative_to(base).as_posix())
        with zipfile.ZipFile(wheel) as packaged:
            for name in packaged.namelist():
                if not name.endswith('/'):
                    archive.writestr(name, packaged.read(name))
        archive.write(source / 'LICENSE', 'LEGENDARY-LICENSE')
        archive.writestr('vexa-legendary-source.json', json.dumps(lock, indent=2))
    manifest = dict(lock, sha256=hashlib.sha256(output.read_bytes()).hexdigest())
    output.with_suffix('.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8', newline='\n')
    print(output, output.stat().st_size, manifest['sha256'])


if __name__ == '__main__':
    main()
