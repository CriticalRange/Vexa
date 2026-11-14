"""Build the Windows ABI probe using the installed Android NDK LLVM tools."""
from pathlib import Path
import os, subprocess
root = Path(__file__).resolve().parents[2]
bin_dir = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin'
build = root / 'build/wine-direct-syscall-probe'
build.mkdir(exist_ok=True)
exports = ['GetModuleHandleA','GetProcAddress','VirtualAlloc','CreateFileA','WriteFile','CloseHandle','ExitProcess','IsDebuggerPresent','CheckRemoteDebuggerPresent']
(build/'kernel32.def').write_text('LIBRARY kernel32.dll\nEXPORTS\n'+'\n'.join(exports))
subprocess.run([str(bin_dir/'llvm-dlltool.exe'),'-m','i386:x86-64','-d',str(build/'kernel32.def'),'-l',str(build/'kernel32.lib')],check=True)
subprocess.run([str(bin_dir/'clang.exe'),'--target=x86_64-pc-windows-msvc','-c','-O1','-fno-stack-protector','-fno-builtin','-o',str(build/'probe.obj'),str(root/'guest-tests/compat/wine_direct_syscall_probe.c')],check=True)
subprocess.run([str(bin_dir/'ld.lld.exe'),'-flavor','link','/entry:probe_entry','/subsystem:console','/nodefaultlib','/out:'+str(build/'probe.exe'),str(build/'probe.obj'),str(build/'kernel32.lib')],check=True)
print(build/'probe.exe')
