"""Build ABI-specific network metadata compatibility libraries for Proton."""
from pathlib import Path
import os,subprocess,shutil
root=Path(__file__).resolve().parents[2]
cc=Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
for arch,triple,multiarch,version in [('x86_64','x86_64-linux-gnu','x86_64-linux-gnu','GLIBC_2.2.5'),('i386','i686-linux-gnu','i386-linux-gnu','GLIBC_2.1')]:
 out=root/'build/netif'/arch;out.mkdir(parents=True,exist_ok=True)
 (out/'exports.map').write_text(version+' { global: if_nameindex; local: *; };\n')
 subprocess.run([str(cc),'--target='+triple,'--sysroot='+str(root/'guest-tests/graphics/rootfs'),'-O2','-Wall','-Wextra','-Werror','-fPIC','-shared','-fuse-ld=lld','-Wl,-soname,libvexa_netif.so','-Wl,--version-script,'+str(out/'exports.map'),str(root/'guest-tests/compat/libvexa_netif.c'),'-o',str(out/'libvexa_netif.so'),'-ldl'],check=True)
 dest=root/'app/src/main/assets/compat/netif'/arch;dest.mkdir(parents=True,exist_ok=True);shutil.copy2(out/'libvexa_netif.so',dest)
 print(out/'libvexa_netif.so')
