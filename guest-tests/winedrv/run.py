"""Builds and runs logic_test.cpp on the PC with llvm-mingw, and checks that the patch has the same shared headers."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE, SOURCES = Path(__file__).resolve().parent, ROOT / "app/src/main/cpp/winedrv"
SHARED = ("protocol.h", "wire_io.h", "pixel_stream.h", "modes.h", "pixels.h")


def shared_headers():
    patch = (ROOT / "scripts/patches/proton/0010-winevexa-drv.patch").read_text(encoding="utf-8")
    for name in SHARED:
        part = re.search(rf"^diff --git a/dlls/winevexa\.drv/{re.escape(name)} .*?^@@ .*?\n(.*?)(?=^diff --git |\Z)", patch, re.S | re.M)
        copy = "".join(line[1:] for line in part.group(1).splitlines(True)) if part else ""
        if copy != (SOURCES / name).read_text(encoding="utf-8"):
            raise SystemExit(f"{name} differs between app/src/main/cpp/winedrv and the Wine patch")
    print("winedrv shared headers: ok")


def main():
    compiler = sys.argv[1] if len(sys.argv) > 1 else str(max(ROOT.parent.glob("llvm-mingw/llvm-mingw-*-ucrt-x86_64"),
                                                            default=Path()) / "bin/x86_64-w64-mingw32-clang++.exe")
    with tempfile.TemporaryDirectory() as folder:
        program = Path(folder) / "logic_test.exe"
        subprocess.run([compiler, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-static", "-fsanitize=undefined",
                        "-fsanitize-trap=undefined", f"-I{HERE / 'fake'}", f"-I{SOURCES}", HERE / "logic_test.cpp", "-o", program], check=True)
        subprocess.run([program], check=True)
    shared_headers()


main()
