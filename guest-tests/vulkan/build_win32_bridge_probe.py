"""Build a freestanding Win32 Vulkan/Wine ABI regression probe."""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]
NDK = Path(os.environ.get('NDK', str(Path.home() / 'AppData/Local/Android/Sdk/ndk/29.0.14206865')))
BIN = NDK / 'toolchains/llvm/prebuilt/windows-x86_64/bin'
SDK = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10/Lib'
libraries = sorted(SDK.glob('*/um/x86/kernel32.lib'), key=lambda p: tuple(int(x) for x in p.parents[2].name.split('.')))
if not libraries:
    raise SystemExit('Windows SDK x86 kernel32.lib is required')
OUTPUT = ROOT / 'build/vulkan-win32-probe.exe'
OBJ = OUTPUT.with_suffix('.obj')
OUTPUT.parent.mkdir(exist_ok=True)
subprocess.run([str(BIN / 'clang.exe'), '--target=i686-pc-windows-msvc', '-ffreestanding',
                '-fno-stack-protector', '-fno-builtin', '-O1', '-Wall', '-Wextra', '-Werror',
                '-I' + str(ROOT / 'third_party/FEX/External/Vulkan-Headers/include'), '-c',
                str(ROOT / 'guest-tests/vulkan/win32_bridge_probe.c'), '-o', str(OBJ)], check=True)
subprocess.run([str(BIN / 'ld.lld.exe'), '-flavor', 'link', '/entry:probe_entry', '/subsystem:console',
                '/nodefaultlib', '/out:' + str(OUTPUT), str(OBJ), str(libraries[-1])], check=True)
print(OUTPUT)
