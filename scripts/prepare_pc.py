#!/usr/bin/env python3
"""Make this PC ready to build VEXA. `gradlew assembleDebug` runs it first.

It creates what can be created (the FEX checkout at the pinned commit, the host tool
wrappers, thunkgen, the X server library) and names, all at once, what only the user can
install. With everything in place it takes well under a second.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == "nt"
LLVM = "clang+llvm-21.1.8-x86_64-pc-windows-msvc"
LLVM_URL = f"https://github.com/llvm/llvm-project/releases/download/llvmorg-21.1.8/{LLVM}.tar.xz"
SDK_PACKAGES = ("ndk/29.0.14206865", "ndk/30.0.16248370", "cmake/3.22.1", "cmake/4.1.2", "platform-tools")


def say(text):
    print(f"[prepare] {text}", flush=True)


def run(*command, **options):
    subprocess.run([str(item) for item in command], check=True, **options)


def write_if_changed(path, text):
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\r\n")
        say(f"wrote {path}")


def missing_tools(sdk):
    missing = []
    if sys.version_info < (3, 11):
        missing.append(f"Python 3.11 or newer (this is {sys.version.split()[0]}): https://www.python.org/downloads/")
    if not shutil.which("git"):
        missing.append("Git: https://git-scm.com/downloads")
    if not sdk or not sdk.is_dir():
        missing.append("the Android SDK: install Android Studio, or set sdk.dir in local.properties")
        return missing
    absent = [item for item in SDK_PACKAGES if not (sdk / item).is_dir()]
    if absent:
        manager = sdk / "cmdline-tools/latest/bin" / ("sdkmanager.bat" if WINDOWS else "sdkmanager")
        names = " ".join('"' + item.replace("/", ";") + '"' for item in absent)
        missing.append(f'Android SDK packages; install them with: "{manager}" {names}')
    return missing


def fex_checkout(fex):
    if (fex / "FEXCore").is_dir():
        return
    lock = json.loads((ROOT / "scripts/fex.lock.json").read_text(encoding="utf-8"))
    if fex.exists() and any(fex.iterdir()):
        raise SystemExit(f"[prepare] {fex} exists but is not a FEX checkout; move it or pass -PFEX_ROOT")
    say(f"cloning FEX at {lock['commit'][:12]}")
    run("git", "clone", "--branch", lock["branch"], lock["source_repository"], fex)
    run("git", "-C", fex, "checkout", "-B", lock["branch"], lock["commit"])
    run("git", "-C", fex, "submodule", "update", "--init", "--recursive", "--depth", "1")


def visual_studio():
    base = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"))
    vswhere = base / "Microsoft Visual Studio/Installer/vswhere.exe"
    if vswhere.is_file():
        out = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                              "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                             capture_output=True, text=True).stdout.strip()
        script = Path(out) / "VC/Auxiliary/Build/vcvars64.bat"
        if out and script.is_file():
            return script
    raise SystemExit("[prepare] MISSING: Visual Studio Build Tools with 'Desktop development with C++' "
                     "(builds thunkgen): https://visualstudio.microsoft.com/visual-cpp-build-tools/")


def thunkgen(fex, sdk, output):
    """The generator of the thunk libraries. It runs on the PC and needs LLVM's own libraries."""
    if (output / "thunkgen.exe").is_file():
        return
    vcvars = visual_studio()
    tools = fex / ".hosttools"
    llvm = tools / LLVM
    if not (llvm / "lib/cmake/clang").is_dir():
        archive = tools / f"{LLVM}.tar.xz"
        if not archive.is_file():
            say(f"downloading {LLVM_URL} (about 1 GB)")
            tools.mkdir(parents=True, exist_ok=True)
            partial = archive.with_name(archive.name + ".part")
            request = urllib.request.Request(LLVM_URL, headers={"User-Agent": "vexa-build"})
            with urllib.request.urlopen(request, timeout=60) as response, open(partial, "wb") as stream:
                shutil.copyfileobj(response, stream, 1 << 20)
            os.replace(partial, archive)
        say("unpacking LLVM")
        with tarfile.open(archive) as stream:
            stream.extractall(tools, filter="data")
        archive.unlink()
    # Its own headers: another LLVM on this PC would otherwise lend it ones it cannot read.
    headers = next((llvm / "lib/clang").iterdir())
    say("building thunkgen")
    cmake = sdk / "cmake/4.1.2/bin"
    script = output.parent / "build-thunkgen.cmd"
    script.write_text(
        f'@call "{vcvars}" >nul || exit /b 1\r\n'
        f'"{cmake / "cmake.exe"}" -S "{fex / "Data/CMake/thunkgen_host"}" -B "{output}" -G Ninja '
        f'-DCMAKE_MAKE_PROGRAM="{(cmake / "ninja.exe").as_posix()}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl '
        f'-DLLVM_DIR="{(llvm / "lib/cmake/llvm").as_posix()}" -DClang_DIR="{(llvm / "lib/cmake/clang").as_posix()}" '
        f'-DCLANG_RESOURCE_DIR="{headers.as_posix()}" || exit /b 1\r\n'
        f'"{cmake / "cmake.exe"}" --build "{output}" --target thunkgen\r\n', encoding="utf-8", newline="")
    try:
        run("cmd", "/c", script)
    finally:
        script.unlink()


def x_server():
    lock = json.loads((ROOT / "scripts/real_x11.lock.json").read_text(encoding="utf-8"))
    source, target = ROOT / "scripts/prebuilt/libXlorie.so", ROOT / lock["output"]

    def right(path):
        return path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == lock["library_sha256"]

    if right(target):
        return
    if not right(source):
        raise SystemExit(f"[prepare] {source} is missing or differs from scripts/real_x11.lock.json")
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    say(f"copied {target.name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--fex-root", type=Path, default=ROOT / "third_party/FEX")
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--thunkgen-dir", type=Path, help="default: <FEX>/build-thunkgen-host")
    options = parser.parse_args()
    missing = missing_tools(options.sdk)
    if missing:
        raise SystemExit("[prepare] MISSING on this PC:\n" + "\n".join(f"  - {item}" for item in missing))
    fex = options.fex_root.resolve()
    fex_checkout(fex)
    x_server()
    if WINDOWS:
        write_if_changed(fex / ".hosttools/python3.cmd", f'@echo off\n"{sys.executable}" %*\n')
        # CMake looks for this exact name; the guest libraries find it through PATH.
        write_if_changed(fex / ".hosttools/pkg-config.bat",
                         '@echo off\nif "%1"=="--version" (echo 0.29.2) & exit /b 0\nexit /b 1\n')
        thunkgen(fex, options.sdk, options.thunkgen_dir or fex / "build-thunkgen-host")


if __name__ == "__main__":
    main()
