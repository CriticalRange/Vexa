#!/usr/bin/env python3
"""Launch an installed native Linux game on the phone, for testing.

  launch_linux_game.py <directory under files/guests> <executable> [--cwd SUBDIR] [--env K=V]... [-- game args]

Artifacts (guest stdout, FEX log, crash log) land in files/artifacts/<directory>.
"""
import argparse
import subprocess

PKG = "com.critical.vexaemulator"
ROOT = f"/data/user/0/{PKG}/files"


def sh(*parts):
    quoted = " ".join("'" + part.replace("'", "'\\''") + "'" for part in parts)
    return subprocess.run(["adb", "shell", quoted], capture_output=True, text=True, check=True).stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game")
    parser.add_argument("executable")
    parser.add_argument("--cwd", default="")
    parser.add_argument("--env", action="append", default=[])
    parser.add_argument("args", nargs="*")
    options = parser.parse_args()
    game = f"{ROOT}/guests/{options.game}"
    artifacts = f"{ROOT}/artifacts/{options.game}"
    workdir = f"{game}/{options.cwd}".rstrip("/")
    apk = sh("pm", "path", PKG).split("package:", 1)[1].splitlines()[0]
    native = apk.rsplit("/", 1)[0] + "/lib/arm64"
    env = {
        "DISPLAY": ":0", "SDL_VIDEODRIVER": "x11", "HOME": game,
        "SDL_JOYSTICK_DISABLE_UDEV": "1", "SDL_HIDAPI_JOYSTICK_DISABLE_UDEV": "1", "SDL_JOYSTICK_HIDAPI": "0",
        "VEXA_REEXEC": f"{native}/libvexaloader.so", "VEXA_ROOTFS": f"{ROOT}/rootfs",
        "VEXA_THUNK_HOST": f"{ROOT}/thunks/host", "VEXA_THUNK_GUEST": f"{ROOT}/thunks/guest",
        "VEXA_WORKDIR": workdir, "VEXA_ARTIFACTS": artifacts,
    }
    env.update(item.split("=", 1) for item in options.env)
    sh("am", "force-stop", PKG)
    # Downloads do not always carry the mode bit; the app sets it on its own launches too.
    sh("run-as", PKG, "chmod", "+x", f"{game}/{options.executable}")
    # directEnv/directArgs are comma-separated string arrays for `am`.
    joined = ",".join(f"{key}={value}".replace(",", "\\,") for key, value in env.items())
    command = ["am", "start", "-n", f"{PKG}/.GameActivity", "--ez", "directLaunch", "true",
               "--es", "directExecutable", f"{game}/{options.executable}", "--es", "directRootfs", f"{ROOT}/rootfs",
               "--es", "directThunkHost", f"{ROOT}/thunks/host", "--es", "directThunkGuest", f"{ROOT}/thunks/guest",
               "--es", "directWorkdir", workdir, "--es", "directArtifacts", artifacts, "--esa", "directEnv", joined]
    if options.args:
        command += ["--esa", "directArgs", ",".join(arg.replace(",", "\\,") for arg in options.args)]
    print(sh(*command).strip())


if __name__ == "__main__":
    main()
