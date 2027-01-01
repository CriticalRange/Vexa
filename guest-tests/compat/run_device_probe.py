#!/usr/bin/env python3
"""Run fex_runtime_probe on a connected phone, isolated from the app's own data.

Everything lives in files/fex-probe inside the debuggable app, so installed games
and prefixes are never touched. The native libraries under test are pushed there
too: a FEX change can be checked and compared without installing an APK.

  run_device_probe.py --probe PROBE --libs new=DIR [--libs old=DIR] [--env K=V]
                      [--mode check|bench|sweep] [--runs N]
"""
import argparse
import subprocess
import sys
from pathlib import Path

PACKAGE = "com.critical.vexaemulator"
BASE = f"/data/data/{PACKAGE}/files/fex-probe"
STAGE = "/data/local/tmp/vexa-fex-probe"
LIBRARIES = ("libvexa.so", "libvexaloader.so", "libvexareserve.so", "libc++_shared.so")


def adb(*args, check=True, timeout=180):
    result = subprocess.run(["adb", *args], capture_output=True, text=True, errors="replace", timeout=timeout)
    if check and result.returncode:
        sys.exit(f"adb {' '.join(args)} failed ({result.returncode}):\n{result.stdout}{result.stderr}")
    return result


def app(script, **kwargs):
    return adb("shell", f"run-as {PACKAGE} sh -c '{script}'", **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--libs", action="append", required=True, metavar="NAME=DIR")
    parser.add_argument("--env", action="append", default=[], metavar="K=V")
    parser.add_argument("--mode", choices=("check", "bench", "sweep"), default="check")
    parser.add_argument("--runs", type=int, default=1)
    options = parser.parse_args()

    adb("shell", f"mkdir -p {STAGE}")
    app(f"mkdir -p {BASE}/rootfs/bin {BASE}/thunks/host {BASE}/thunks/guest {BASE}/artifacts && : > {BASE}/rootfs/probe-rootfs-only")
    adb("push", str(options.probe), f"{STAGE}/probe")
    app(f"cp {STAGE}/probe {BASE}/rootfs/bin/probe && chmod 700 {BASE}/rootfs/bin/probe")
    failed = False
    variants = []
    for item in options.libs:
        name, _, directory = item.partition("=")
        for library in LIBRARIES:
            adb("push", str(Path(directory) / library), f"{STAGE}/{library}")
        app(f"mkdir -p {BASE}/{name} && cd {STAGE} && cp {' '.join(LIBRARIES)} {BASE}/{name}/ && chmod 700 {BASE}/{name}/*")
        variants.append(name)
    # Interleave the variants so that heat and clock changes hit all of them alike.
    for run in range(options.runs):
        for name in variants:
            env = " ".join([
                f"VEXA_ROOTFS={BASE}/rootfs", f"VEXA_THUNK_HOST={BASE}/thunks/host", f"VEXA_THUNK_GUEST={BASE}/thunks/guest",
                f"VEXA_WORKDIR={BASE}/rootfs", f"VEXA_ARTIFACTS={BASE}/artifacts", f"VEXA_REEXEC={BASE}/{name}/libvexaloader.so",
                f"LD_LIBRARY_PATH={BASE}/{name}", *options.env])
            result = app(f"cd {BASE} && {env} timeout 150 ./{name}/libvexaloader.so {BASE}/rootfs/bin/probe {options.mode}",
                         check=False)
            print(f"== {name} run {run + 1}: exit {result.returncode}")
            print("\n".join(line for line in (result.stdout + result.stderr).splitlines() if line.strip()))
            failed |= result.returncode != 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
