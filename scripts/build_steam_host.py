"""Builds what lets Valve's ARM64 Steam client run inside VEXA, from app/src/main/cpp/steamhost.

  libvexasteamld.so      the program in the APK that starts the client (Android code, no libc)
  libvexasteamcompat.so  preloaded into the client (ARM64 glibc code)
  libvexa_steam_game.so  preloaded into emulated games that use the client (x86-64 and i386)

Nothing is downloaded: the glibc libraries are linked against stand-ins made here.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "app/src/main/cpp/steamhost"
NATIVE = ROOT / "app/src/main/jniLibs/arm64-v8a"
GAMES = ROOT / "app/src/main/assets/compat/steam_game"
COMMON = ["-O2", "-fPIC", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fvisibility=hidden", "-Wall",
          "-Werror", "-Wno-misleading-indentation", "-Wno-incompatible-library-redeclaration", "-nostdlib", "-fuse-ld=lld"]
# Programs that do not load these themselves (bash, lsof) still need them for the preload library.
LIBRARIES = {"libc.so.6": None, "libdl.so.2": ["dlsym"], "libpthread.so.0": ["pthread_mutex_lock", "pthread_mutex_unlock"]}


def run(*command):
    result = subprocess.run([str(part) for part in command], capture_output=True, text=True)
    if result.returncode:
        raise SystemExit(f"{' '.join(map(str, command))}\n{result.stdout}{result.stderr}")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ndk", type=Path, required=True)
    tools = next((parser.parse_args().ndk / "toolchains/llvm/prebuilt").iterdir()) / "bin"
    suffix = ".exe" if os.name == "nt" else ""
    clang, nm, readelf = (tools / (name + suffix) for name in ("clang", "llvm-nm", "llvm-readelf"))
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        loader = work / "libvexasteamld.so"
        run(clang, "--target=aarch64-linux-android29", *COMMON, "-mno-outline-atomics", "-static-pie",
            "-Wl,--no-dynamic-linker,-z,max-page-size=16384", SOURCE / "steam_loader.c", "-o", loader)
        if re.search(r"contains [1-9]", run(readelf, "-r", loader)):
            raise SystemExit("steam_loader.c needs relocations, which nobody applies")
        outputs = {NATIVE / loader.name: loader}

        compat = ["--target=aarch64-linux-gnu", *COMMON, "-mno-outline-atomics", "-shared", "-Wl,--hash-style=gnu"]
        plain = work / "plain.so"
        run(clang, *compat, SOURCE / "steam_compat.c", "-o", plain)
        needed = set(re.findall(r"\bU (\w+)", run(nm, "-D", "--undefined-only", plain)))
        stubs = []
        for soname, symbols in LIBRARIES.items():
            names = symbols or sorted(needed - {name for some in LIBRARIES.values() for name in some or []})
            code = work / (soname + ".c")
            code.write_text("".join(f"void {name}(void) {{}}\n" for name in names), encoding="utf-8")
            stub = work / soname
            run(clang, "--target=aarch64-linux-gnu", "-shared", "-nostdlib", "-fPIC", "-ffreestanding", "-fno-builtin",
                "-fuse-ld=lld", f"-Wl,-soname,{soname}", code, "-o", stub)
            stubs.append(stub)
        host = work / "libvexasteamcompat.so"
        run(clang, *compat, f"-Wl,-soname,{host.name},-z,defs", SOURCE / "steam_compat.c", *stubs, "-o", host)
        outputs[NATIVE / host.name] = host

        for arch in ("x86_64", "i386"):
            game = work / arch / "libvexa_steam_game.so"
            game.parent.mkdir()
            run(clang, f"--target={arch}-linux-gnu", "-DVEXA_STEAM_GAME", *COMMON, "-shared",
                f"-Wl,--hash-style=gnu,-soname,{game.name}", SOURCE / "steam_compat.c", "-o", game)
            outputs[GAMES / arch / game.name] = game
        for target, built in outputs.items():
            data = built.read_bytes()
            if not target.is_file() or target.read_bytes() != data:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
    print("STEAM_HOST", ", ".join(path.name for path in outputs))


if __name__ == "__main__":
    sys.exit(main())
