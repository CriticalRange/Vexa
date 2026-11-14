import subprocess, sys, time, pathlib

PKG = "com.critical.vexaemulator"
ROOT = f"/data/user/0/{PKG}/files"
OUT = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "tmp/wine_ld_probe")
DURATION = int(sys.argv[5]) if len(sys.argv) > 5 else 60
WINEDEBUG = sys.argv[2] if len(sys.argv) > 2 else "err+all,+loaddll,+x11drv"

def adb(*a, check=False, text=True):
    return subprocess.run(["adb", *a], capture_output=True, text=text, check=check)

CAP = f"{ROOT}/cap"
LOOP = f"""
mkdir -p {CAP}; rm -rf {CAP}/*
H={ROOT}/artifacts/headless
end=$(( $(date +%s) + {DURATION} ))
while [ $(date +%s) -lt $end ]; do
  for f in fex_stderr.log guest_stdout.log; do
    [ -f $H/$f ] && cp $H/$f {CAP}/$f.tmp 2>/dev/null && mv {CAP}/$f.tmp {CAP}/$f
  done
  for d in $H/processes/*; do
    [ -d "$d" ] || continue
    p=$(basename $d); mkdir -p {CAP}/processes/$p
    for f in $d/*; do [ -f "$f" ] && cp "$f" {CAP}/processes/$p/ 2>/dev/null; done
  done
done
"""

adb("shell", "am", "force-stop", PKG)
time.sleep(2)
(OUT).mkdir(parents=True, exist_ok=True)
pathlib.Path("tmp").mkdir(exist_ok=True)
pathlib.Path("tmp/cap.sh").write_bytes(LOOP.encode())
adb("push", "tmp/cap.sh", "/data/local/tmp/cap.sh")
adb("shell", "chmod 644 /data/local/tmp/cap.sh")
loop = subprocess.Popen(["adb", "shell", f"run-as {PKG} sh /data/local/tmp/cap.sh"])
time.sleep(0.5)
env = ",".join([
    "SteamAppId=90000011", "SteamGameId=90000011", "PROTON_NO_ESYNC=1", "PROTON_NO_FSYNC=1",
    "PROTON_USE_XALIA=0", "PROTON_USE_ARM64=0",
    "WINEDEBUG=" + WINEDEBUG.replace(",", "\\,"),
] + (sys.argv[3].split(";") if len(sys.argv) > 3 else []))
cmd = ["am", "start", "-n", f"{PKG}/.runtime.HeadlessLaunchActivity",
       "--es", "exe", (sys.argv[4] if len(sys.argv) > 4 else f"{ROOT}/proton-rootfs/opt/vexa/vexa_d3d11_clear.exe"),
       "--ei", "width", "1280", "--ei", "height", "720", "--ei", "ttlMinutes", "4",
       "--esa", "env", env]
shell_cmd = " ".join("'" + c.replace("'", "'\\''") + "'" for c in cmd)
print(adb("shell", shell_cmd).stdout)
loop.wait()

def pull(rel):
    r = adb("exec-out", "run-as", PKG, "cat", f"{CAP}/{rel}", text=False)
    return r.stdout

ls = adb("shell", f"run-as {PKG} find {CAP} -type f").stdout.split()
for f in ls:
    rel = f[len(CAP) + 1:]
    dst = OUT / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(pull(rel))
    print(rel, dst.stat().st_size)
