"""Build/stage both x86 ALSA bridge and refresh runtime asset stamp."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
SDK = Path(os.environ.get("ANDROID_SDK_ROOT") or os.environ.get("ANDROID_HOME") or str(Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk"))
CC = os.environ.get("VEXA_GUEST_CC") or str(SDK / "ndk/29.0.14206865/toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe")
SYSROOT = ROOT / "guest-tests/graphics/rootfs"
VERSION = ROOT / "guest-tests/audio/libasound.version"
for arch, target, multiarch in [("x86_64", "x86_64-linux-gnu", "x86_64-linux-gnu"),
                                ("i386", "i686-linux-gnu", "i386-linux-gnu")]:
    output = ROOT / ("guest-tests/audio/libasound.so.2" if arch == "x86_64" else "guest-tests/audio/i386/libasound.so.2")
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([CC, "--target=" + target, f"--sysroot={SYSROOT}", "-fPIC", "-shared", "-fno-stack-protector", "-O2", "-fuse-ld=lld", "-Wl,-soname,libasound.so.2", f"-Wl,--version-script,{VERSION}", str(ROOT / "guest-tests/audio/libasound_openal.c"), str(ROOT / "guest-tests/audio/libasound_stubs.c"), "-o", str(output), "-lc", "-ldl"], check=True)
    for base in (SYSROOT, ROOT / "app/src/main/assets/runtime/rootfs"):
        destination = base / "usr/lib" / multiarch / "libasound.so.2"
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(output, destination)
sys.path.insert(0, str(ROOT / "guest-tests/graphics"))
from stage_sdl3_thunks import update_stamp
update_stamp()
print("ALSA_BRIDGE_READY")
