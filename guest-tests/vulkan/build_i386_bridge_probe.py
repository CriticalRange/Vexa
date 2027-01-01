"""Build the i386 Vulkan ABI/device/memory regression probe (no device changes)."""
import argparse
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]
NDK = Path(os.environ.get('NDK', str(Path.home() / 'AppData/Local/Android/Sdk/ndk/29.0.14206865')))
CC = NDK / 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
SYSROOT = ROOT / 'guest-tests/graphics/rootfs'
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--arch', choices=('i386', 'x86_64'), default='i386')
arch = parser.parse_args().arch
triplet = 'i686-linux-gnu' if arch == 'i386' else 'x86_64-linux-gnu'
multiarch = 'i386-linux-gnu' if arch == 'i386' else 'x86_64-linux-gnu'
OUTPUT = ROOT / ('build/vulkan-i386-probe' if arch == 'i386' else 'build/vulkan-amd64-probe')
OUTPUT.parent.mkdir(exist_ok=True)
subprocess.run([str(CC), '--target=' + triplet, '--sysroot=' + str(SYSROOT), '-fuse-ld=lld',
                '-O1', '-Wall', '-Wextra', '-Werror',
                '-I' + str(ROOT / 'third_party/FEX/External/Vulkan-Headers/include'),
                str(ROOT / 'guest-tests/vulkan/i386_bridge_probe.c'), '-o', str(OUTPUT),
                '-L' + str(SYSROOT / 'usr/lib' / multiarch), '-l:libvulkan.so.1'], check=True)
print(OUTPUT)
