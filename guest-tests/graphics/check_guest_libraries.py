"""Check that the staged guest libraries can be loaded on their own.

A guest library that is absent, or that lacks a symbol another one imports, only
shows up on the phone as a game that does not start. Report it at build time.
"""
import os
from pathlib import Path
import subprocess
import sys

RUNTIME = Path(__file__).resolve().parents[2] / "app/src/main/assets/runtime"
# Overlaid with thunks on the device, so no file in the rootfs provides them.
THUNK_LIBRARIES = {"libGL.so.1", "libEGL.so.1", "libGLESv2.so.2", "libOpenGL.so.0"}
THUNK_PREFIXES = ("gl", "egl")
ARCHITECTURES = {"x86_64-linux-gnu": (2, 62), "i386-linux-gnu": (1, 3)}


def symbols(nm, path, option):
    output = subprocess.run([nm, "-D", option, str(path)], capture_output=True, text=True, check=True).stdout
    for line in output.splitlines():
        fields = line.split()
        if len(fields) >= 2:
            yield fields[-2], fields[-1].replace("@@", "@")


def check(nm):
    from stage_i386_runtime import needed
    problems = []
    for multiarch, machine in ARCHITECTURES.items():
        directory = RUNTIME / "rootfs/usr/lib" / multiarch
        files = {path.name: path for path in sorted(directory.glob("*.so*"))}
        exported = {name: {symbol for _, symbol in symbols(nm, path, "--defined-only")} for name, path in files.items()}
        names = {symbol.split("@")[0] for table in exported.values() for symbol in table}
        versions = {symbol.split("@")[1] for table in exported.values() for symbol in table if "@" in symbol}
        everything = set().union(*exported.values()) if exported else set()
        for library, path in files.items():
            for dependency in needed(path, machine):
                if dependency not in files and dependency not in THUNK_LIBRARIES:
                    problems.append(f"{multiarch}/{library}: needs {dependency}, which is not staged")
            for kind, symbol in symbols(nm, path, "--undefined-only"):
                name, _, version = symbol.partition("@")
                if kind != "U" or name.startswith(THUNK_PREFIXES):
                    continue
                if name not in names:
                    problems.append(f"{multiarch}/{library}: imports {symbol}, which nothing provides")
                # A library without versions satisfies any version; one that
                # has them must carry the right one.
                elif version in versions and symbol not in everything:
                    problems.append(f"{multiarch}/{library}: imports {symbol}, provided only under another version")
    return problems


if __name__ == "__main__":
    nm = os.environ.get("VEXA_GL_NM") or sys.argv[1]
    found = check(nm)
    if found:
        raise SystemExit("guest libraries would fail to load:\n  " + "\n  ".join(found))
    print("GUEST_LIBRARIES_OK", flush=True)
