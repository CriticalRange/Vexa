"""Launch a Windows executable through GameActivity (real X11 + Proton).

The X screen stays 1280x720. Usage:
  python scripts/launch_windows_game.py <exe path inside app files or file name under proton-rootfs/opt/vexa> [KEY=VALUE ...]
"""
import subprocess
import sys

PKG = "com.critical.vexaemulator"
ROOT = f"/data/user/0/{PKG}/files"
exe = sys.argv[1]
if not exe.startswith("/"):
    exe = f"{ROOT}/proton-rootfs/opt/vexa/{exe}"
env = [
    "SteamAppId=90000011",
    "SteamGameId=90000011",
    "PROTON_NO_ESYNC=1",
    "PROTON_NO_FSYNC=1",
    "PROTON_USE_XALIA=0",
    "PROTON_USE_ARM64=0",
    *sys.argv[2:],
]


def sh(*parts):
    return subprocess.run(
        ["adb", "shell", " ".join("'" + p.replace("'", "'\\''") + "'" for p in parts)],
        capture_output=True,
        text=True,
    )


sh("am", "force-stop", PKG)
subprocess.run(["adb", "shell", f"run-as {PKG} rm -rf files/artifacts/windows-90000011"])
workdir = exe.rsplit("/", 1)[0]
print(sh(
    "am", "start", "-n", f"{PKG}/.GameActivity",
    "--ez", "directLaunch", "true",
    "--es", "directExecutable", exe,
    "--es", "directRootfs", f"{ROOT}/proton-rootfs",
    "--es", "directThunkHost", f"{ROOT}/thunks/host",
    "--es", "directThunkGuest", f"{ROOT}/thunks/guest",
    "--es", "directWorkdir", workdir,
    "--es", "directArtifacts", f"{ROOT}/artifacts/windows-90000011",
    "--esa", "directEnv", ",".join(item.replace(",", "\\,") for item in env),
).stdout)
