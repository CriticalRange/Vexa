#!/usr/bin/env python3
"""Build VEXA's pinned native Fossilize capture/replay tools without resetting sources."""
from pathlib import Path
import hashlib, json, os, shutil, subprocess
ROOT = Path(__file__).resolve().parents[1]
lock = json.loads((ROOT / 'scripts/fossilize.lock.json').read_text())
source = ROOT / 'third_party/Fossilize'
def run(*args, cwd=ROOT):
    subprocess.run([str(x) for x in args], cwd=cwd, check=True)
if not (source / '.git').exists():
    run('git', 'clone', '--no-checkout', lock['source'], source)
    run('git', 'checkout', lock['commit'], cwd=source)
head = subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD']).decode().strip()
if head != lock['commit']:
    raise SystemExit('Fossilize checkout differs from scripts/fossilize.lock.json; preserving it.')
run('git', 'submodule', 'update', '--init', '--recursive', cwd=source)
patch = ROOT / lock['patch']
check = subprocess.run(['git', '-C', str(source), 'apply', '--check', str(patch)], capture_output=True)
if check.returncode == 0:
    run('git', 'apply', patch, cwd=source)
else:
    reverse = subprocess.run(['git', '-C', str(source), 'apply', '--reverse', '--check', str(patch)], capture_output=True)
    if reverse.returncode:
        raise SystemExit('Fossilize patch conflicts with local changes; preserving checkout.')
sdk = Path(os.environ.get('ANDROID_SDK_ROOT') or os.environ.get('ANDROID_HOME') or str(Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk'))
ndk = Path(os.environ.get('ANDROID_NDK_ROOT') or sdk / 'ndk/30.0.16248370')
cmake = sdk / ('cmake/4.1.2/bin/cmake.exe' if os.name == 'nt' else 'cmake/4.1.2/bin/cmake')
if not cmake.exists(): cmake = Path(shutil.which('cmake') or 'cmake')
ninja = cmake.parent / ('ninja.exe' if os.name == 'nt' else 'ninja')
build = ROOT / 'build/fossilize-android'
run(cmake, '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM='+str(ninja),
    '-DCMAKE_TOOLCHAIN_FILE='+str(ndk/'build/cmake/android.toolchain.cmake'), '-DANDROID_ABI=arm64-v8a',
    '-DANDROID_PLATFORM=android-28', '-DCMAKE_BUILD_TYPE=Release', '-DFOSSILIZE_TESTS=OFF',
    '-DSPIRV_SKIP_TESTS=ON', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5', '-DFOSSILIZE_LAYER_CAPTURE_SIGSEGV=OFF')
run(cmake, '--build', build, '--target', 'VkLayer_fossilize', 'fossilize-replay', 'fossilize-merge-db', '-j', '6')
out = ROOT/'app/src/main/jniLibs/arm64-v8a'; out.mkdir(parents=True,exist_ok=True)
llvm = ndk/'toolchains/llvm/prebuilt'/('windows-x86_64' if os.name=='nt' else 'linux-x86_64')/'bin'
manifest = dict(lock)
manifest['patchSha256'] = hashlib.sha256(patch.read_bytes()).hexdigest()
manifest['binaries'] = {}
for src, name in [('layer/libVkLayer_fossilize.so','libVkLayer_fossilize.so'),
                  ('cli/fossilize-replay','libvexashaderreplay.so'),('cli/fossilize-merge-db','libvexashadermerge.so')]:
    dest=out/name;shutil.copy2(build/src,dest)
    run(llvm/('llvm-strip.exe' if os.name=='nt' else 'llvm-strip'),'--strip-debug',dest)
    manifest['binaries'][name]=hashlib.sha256(dest.read_bytes()).hexdigest()
(ROOT/'build/shader-tools-manifest.json').write_text(json.dumps(manifest,indent=2) + '\n', encoding='utf-8', newline='\n')
print('Native shader capture, replay and merge tools staged.')
