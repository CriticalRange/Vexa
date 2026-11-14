"""Cross-build Linux x86-64 regression tests for the Proton GLX once shim.

Run the resulting glx_once_test under FEX with LD_PRELOAD=libvexa_glxonce.so
and the absolute path to winex11.drv.so as its sole argument. No device writes.
"""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]
NDK = Path(os.environ.get('NDK', str(Path.home() / 'AppData/Local/Android/Sdk/ndk/30.0.16248370')))
CC = NDK / 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
OUT = ROOT / 'build/glx-once-tests'
OUT.mkdir(parents=True, exist_ok=True)
common = [str(CC), '--target=x86_64-linux-gnu',
          '--sysroot=' + str(ROOT / 'guest-tests/graphics/rootfs'),
          '-O1', '-Wall', '-Wextra', '-Werror']
shim = ROOT / 'guest-tests/x11-fake'
compat = ROOT / 'guest-tests/compat'
for output, sources, flags in [
    ('libvexa_glxonce.so', [shim / 'libvexa_glxonce.c'],
     ['-fPIC', '-shared', '-Wl,--version-script,' + str(shim / 'libvexa_glxonce.map')]),
    ('winex11.drv.so', [compat / 'glx_once_wine_fixture.c'],
     ['-fPIC', '-shared', '-fno-optimize-sibling-calls']),
    ('glx_once_test', [compat / 'glx_once_test.c'], []),
]:
    subprocess.run(common + flags + ['-o', str(OUT / output)] +
                   [str(p) for p in sources] + ['-lpthread', '-ldl'], check=True)
print(OUT)
