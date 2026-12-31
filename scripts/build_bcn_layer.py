#!/usr/bin/env python3
"""Build the pinned local BCn fork for Android; preserve and fingerprint local edits."""
from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]


def run(*args, cwd=ROOT):
    subprocess.run([str(x) for x in args], cwd=cwd, check=True)


def main():
    lock = json.loads((ROOT / 'scripts/bcn_layer.lock.json').read_text())
    source = Path(os.environ.get('VEXA_BCN_SOURCE', ROOT / lock['localSource'])).resolve()
    patch = ROOT / 'scripts/patches/bcn-vexa.patch'
    if not source.exists():
        if not patch.is_file():
            raise SystemExit('Missing VEXA BCn fork patch; refusing an unmodified upstream build.')
        run('git', 'clone', '--no-checkout', lock['source'], source)
        run('git', '-C', source, 'checkout', '-b', 'codex/vexa-astc-persistent-cache', lock['commit'])
        run('git', '-C', source, 'submodule', 'update', '--init', '--recursive')
        run('git', '-C', source, 'apply', '--check', patch)
        run('git', '-C', source, 'apply', patch)
    head = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if head != lock['commit']:
        raise SystemExit('BCn source HEAD differs from bcn_layer.lock.json; preserving it.')
    with tempfile.TemporaryDirectory(prefix='vexa-bcn-index-') as tmp_index:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp_index) / 'index'))
        base = ['git', '-c', 'core.autocrlf=false', '-c', 'core.safecrlf=false', '-C', str(source)]
        subprocess.run([*base, 'read-tree', 'HEAD'], env=env, check=True)
        untracked = [p for p in subprocess.check_output(
            [*base, 'ls-files', '--others', '--exclude-standard', '--', 'CMakeLists.txt', 'src', 'scripts', 'tests'],
            env=env, text=True).splitlines() if p and not p.endswith(('.exe', '.obj', '.pyc')) and '__pycache__' not in p]
        if untracked:
            subprocess.run([*base, 'add', '-N', '--', *untracked], env=env, check=True)
        patch_bytes = subprocess.check_output(
            [*base, 'diff', '--binary', 'HEAD', '--', 'CMakeLists.txt', 'src', 'scripts', 'tests'],
            env=env).replace(b'\r\n', b'\n')
        if not patch.is_file() or patch.read_bytes() != patch_bytes:
            patch.write_bytes(patch_bytes)
        subprocess.run([*base, 'read-tree', 'HEAD'], env=env, check=True)
        subprocess.run([*base, 'apply', '--cached', '--check', str(patch)], env=env, check=True)
    sdk = Path(os.environ.get('ANDROID_SDK_ROOT') or os.environ.get('ANDROID_HOME') or str(Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk'))
    ndk = Path(os.environ.get('ANDROID_NDK_ROOT') or sdk / 'ndk/30.0.16248370')
    host = 'windows-x86_64' if os.name == 'nt' else 'linux-x86_64'
    suffix = '.exe' if os.name == 'nt' else ''
    cmake = sdk / ('cmake/4.1.2/bin/cmake' + suffix)
    if not cmake.exists():
        cmake = Path(shutil.which('cmake') or 'cmake')
    ninja = cmake.parent / ('ninja' + suffix)
    glslc = ndk / 'shader-tools' / host / ('glslc' + suffix)
    slang = Path(os.environ.get('SLANG_COMPILER', ROOT / f"build/tools/slang-{lock['slangVersion']}/bin/slangc{suffix}"))
    if not slang.exists():
        if os.name != 'nt':
            raise SystemExit('Set SLANG_COMPILER to the pinned Slang compiler on this host.')
        archive = ROOT / f"build/tools/slang-{lock['slangVersion']}-windows-x86_64.zip"
        archive.parent.mkdir(parents=True, exist_ok=True)
        if not archive.exists():
            urllib.request.urlretrieve(f"https://github.com/shader-slang/slang/releases/download/v{lock['slangVersion']}/{archive.name}", archive)
        if hashlib.sha256(archive.read_bytes()).hexdigest() != lock['slangWindowsArchiveSha256']:
            raise SystemExit('Pinned Slang archive SHA256 mismatch')
        with zipfile.ZipFile(archive) as package:
            package.extractall(slang.parent.parent)
    if os.name == 'nt' and hashlib.sha256(slang.read_bytes()).hexdigest() != lock['slangWindowsCompilerSha256']:
        raise SystemExit('Pinned Slang compiler SHA256 mismatch')
    build = ROOT / 'build/bcn-android'
    run(cmake, '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=' + str(ninja),
        '-DCMAKE_TOOLCHAIN_FILE=' + str(ndk / 'build/cmake/android.toolchain.cmake'),
        '-DANDROID_ABI=arm64-v8a', '-DANDROID_PLATFORM=android-28', '-DCMAKE_BUILD_TYPE=RelWithDebInfo',
        '-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O2 -g -DNDEBUG', '-DFORCE_GLSL=OFF', '-DBCN_GPU_COUNTERS=OFF',
        '-DSLANG_COMPILER=' + str(slang),
        '-DGLSL_COMPILER=' + str(glslc), '-DOUT_NAME=VkLayer_VEXA_bcn', '-DJSON_LIBRARY_PATH=')
    run(cmake, '--build', build, '--target', 'bcn_layer', '-j', '6')
    out = ROOT / 'app/src/main/jniLibs/arm64-v8a'
    out.mkdir(parents=True, exist_ok=True)
    binary = out / lock['library']
    shutil.copy2(build / lock['library'], binary)
    # Android discovers native layers directly in nativeLibraryDir. Keep the
    # JSON alongside a license/provenance asset for other loaders and review.
    layer_json = json.loads((build / 'libbcn_layer.json').read_text())
    layer_json['layer']['name'] = lock['layer']
    layer_json['layer']['library_path'] = lock['library']
    assets = ROOT / 'app/src/main/assets/compat/bcn'
    assets.mkdir(parents=True, exist_ok=True)
    (assets / 'VkLayer_VEXA_bcn.json').write_text(json.dumps(layer_json, indent=2) + '\n', encoding='utf-8', newline='\n')
    shutil.copy2(source / 'LICENSE', assets / 'LICENSE')
    granite = (source / 'src/bc7.comp').read_text(encoding='utf-8')
    granite = granite[granite.index('/* Copyright'):granite.index('*/') + 2]
    (assets / 'THIRD-PARTY-NOTICES.txt').write_text(
        'Granite BC decoder shaders and helpers:\nCopyright (c) 2020-2023 Hans-Kristian Arntzen\n' + granite + '\n\n' +
        'ASTC/ETC encoder shaders: Copyright (c) 2026 Lee Gao\n' +
        (source / 'LICENSE').read_text(encoding='utf-8').split('\n\n', 2)[2], encoding='utf-8', newline='\n')
    notices = source / 'third_party/libGPUCounters/LICENSE.md'
    if notices.is_file():
        shutil.copy2(notices, assets / 'libGPUCounters-LICENSE')
    files = [p for p in source.rglob('*') if p.is_file()
             and p.relative_to(source).parts[0] in ('src', 'scripts', 'tests', 'CMakeLists.txt',
                                                   'LICENSE', 'libbcn_layer.json.in', 'libbcn_layer_darwin.json.in')
             and '__pycache__' not in p.parts and p.suffix not in ('.exe', '.obj', '.pyc')]
    manifest = dict(lock, head=head, optimization='-O2 -g', gpuCounters=False, shaderCompiler='Slang 2026.22 GLSL output + NDK glslc',
                    patchSha256=hashlib.sha256(patch.read_bytes()).hexdigest(),
                    binarySha256=hashlib.sha256(binary.read_bytes()).hexdigest(),
                    sourceHashes={str(p.relative_to(source)).replace('\\', '/'): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(files)})
    (build / 'bcn-layer-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8', newline='\n')
    (assets / 'bcn-layer-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8', newline='\n')
    print(f'BCn layer staged: {binary} ({binary.stat().st_size} bytes)')


if __name__ == '__main__':
    main()
