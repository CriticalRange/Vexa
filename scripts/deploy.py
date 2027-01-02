#!/usr/bin/env python3
"""Install or update VEXA on the attached phone and check every part of it.

`gradlew assembleDebug` runs this by itself; `-PVEXA_DEPLOY=OFF` turns it off.
Nothing on the phone is redone when it is already right, so a repeat takes seconds:

  app       installed again only when the APK differs
  runtime   guest libraries and thunks; only files whose content differs
  tools     Python for Epic and the X server's keyboard data
  steam-client  Valve's ARM64 client, for games protected by Steam
  arm64     Proton VEXA, the native ARM64 Wine that runs Windows games (see proton_vexa.py)

  python scripts/deploy.py                   everything
  python scripts/deploy.py --runtime-only    only changed guest libraries and thunks
  python scripts/deploy.py --check           change nothing, list what is missing

Games, saves, prefixes and logins are never removed.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
import zipfile

import proton_vexa
import steam_client

ROOT = Path(__file__).resolve().parents[1]
PKG = "com.critical.vexaemulator"
FILES = f"/data/user/0/{PKG}/files"
APK = ROOT / "app/build/outputs/apk/debug/app-debug.apk"
RUNTIME = ROOT / "app/src/main/assets/runtime"
CACHE = ROOT / "third_party/device-runtime"
TOOLS_LOCK = ROOT / "scripts/device/debian-bookworm-tools.lock.json"
STAGING = "/data/local/tmp/vexa-deploy"


class DeployError(Exception):
    pass


def say(text):
    print(f"[deploy] {text}", flush=True)


def sha256(path):
    with open(path, "rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def download(url, path, expected):
    """Fetch url once; path only ever holds a file with the expected hash."""
    if path.is_file():
        if sha256(path) == expected:
            return path
        path.unlink()
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_name(path.name + ".part")
    say(f"downloading {url}")
    for attempt in range(4):
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "vexa-build"})
            with urllib.request.urlopen(request, timeout=60) as response, open(partial, "wb") as output:
                shutil.copyfileobj(response, output, 1 << 20)
            if sha256(partial) != expected:
                raise OSError("SHA-256 does not match")
            os.replace(partial, path)
            return path
        except OSError as error:
            if attempt == 3:
                raise DeployError(f"could not download {url}: {error}") from error
            time.sleep(2 + 3 * attempt)


# --- phone -----------------------------------------------------------------

def find_adb():
    for base in (os.environ.get("ANDROID_SDK_ROOT"), os.environ.get("ANDROID_HOME"),
                 os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk")):
        for name in ("adb.exe", "adb"):
            if base and (Path(base) / "platform-tools" / name).is_file():
                return str(Path(base) / "platform-tools" / name)
    return shutil.which("adb")


class Phone:
    def __init__(self, adb, serial):
        self.base = [adb, "-s", serial]

    def adb(self, *args, check=True):
        result = subprocess.run([*self.base, *map(str, args)], capture_output=True)
        out = (result.stdout + result.stderr).decode("utf-8", "replace")
        if check and result.returncode:
            raise DeployError(f"adb {args[0]} failed: {out.strip()[-600:]}")
        return out

    def shell(self, script, check=True):
        return self.adb("shell", script, check=check)

    def app(self, script, check=True):
        """Run a script as the app, inside its files directory."""
        inner = f"mkdir -p {FILES} && cd {FILES} && {script}".replace("'", "'\\''")
        return self.shell(f"run-as {PKG} sh -c '{inner}'", check=check)

    def extract(self, archive, directory):
        """Unpack a local tar into a directory under files/, over what is there."""
        remote = f"{STAGING}/{Path(archive).name}"
        size = Path(archive).stat().st_size
        # The archive and its contents are on the phone together for a moment.
        free = int(self.shell("df -k /data/local/tmp | tail -1").split()[3]) * 1024
        if free < size * (5 if str(archive).endswith("gz") else 2) + (1 << 29):
            raise DeployError(f"the phone has {free >> 20} MB free, which is too little to unpack {Path(archive).name}")
        self.shell(f"mkdir -p {STAGING}")
        try:
            self.adb("push", archive, remote)
            flags = "-xzf" if str(archive).endswith("gz") else "-xf"
            inner = f"mkdir -p {FILES}/{directory} && cd {FILES}/{directory} && tar {flags} -"
            self.shell(f"run-as {PKG} sh -c '{inner}' < {remote}")
        finally:
            self.shell(f"rm -rf {STAGING}", check=False)


def select_phone():
    adb = find_adb()
    if not adb:
        say("adb was not found, so nothing was installed on a phone")
        return None
    lines = subprocess.run([adb, "devices"], capture_output=True, text=True).stdout.splitlines()[1:]
    states = dict(line.split()[:2] for line in lines if len(line.split()) >= 2)
    wanted = os.environ.get("VEXA_DEVICE") or os.environ.get("ANDROID_SERIAL")
    if wanted:
        states = {serial: state for serial, state in states.items() if serial == wanted}
    ready = [serial for serial, state in states.items() if state == "device"]
    if "unauthorized" in states.values() and not ready:
        raise DeployError("the phone is connected but has not allowed this PC: accept the USB debugging prompt on its screen")
    if not ready:
        say("no phone is connected, so only the APK was built")
        return None
    if len(ready) > 1:
        raise DeployError("several phones are connected; set VEXA_DEVICE to one of: " + ", ".join(ready))
    return Phone(adb, ready[0])


# --- app and runtime -------------------------------------------------------

def installed_apk(phone):
    out = phone.shell(f"pm path {PKG}", check=False)
    paths = [line[8:].strip() for line in out.splitlines() if line.startswith("package:")]
    return next((path for path in paths if path.endswith("base.apk")), None)


INSTALL_HELP = {
    "UPDATE_INCOMPATIBLE": "the installed VEXA was signed with another key. Replacing it means uninstalling it, "
                           "which deletes its games and saves, so this script does not do that.",
    "USER_RESTRICTED": "the phone refused. On Xiaomi turn on 'Install via USB' in Developer options and accept the prompt.",
    "INSUFFICIENT_STORAGE": "the phone does not have enough free space.",
}


def install_app(phone, apk, check):
    remote = installed_apk(phone)
    if remote and phone.shell(f"sha256sum {remote}").split()[0] == sha256(apk):
        say("app: up to date")
    elif check:
        return [f"app: {'differs from the built APK' if remote else 'not installed'}"]
    else:
        out = phone.adb("install", "-r", apk, check=False)
        if "Success" not in out:
            reason = next((text for key, text in INSTALL_HELP.items() if key in out), out.strip()[-400:])
            raise DeployError(f"app: installation failed: {reason}")
        say("app: installed")
        remote = installed_apk(phone)
    with zipfile.ZipFile(apk) as archive:
        wanted = {name.rsplit("/", 1)[1] for name in archive.namelist() if name.startswith("lib/arm64-v8a/")}
    present = set(phone.shell(f"ls {remote.rsplit('/', 1)[0]}/lib/arm64").split())
    return [f"app: native library {name} is not on the phone" for name in sorted(wanted - present)]


def phone_hashes(phone, directories):
    out = phone.app(f"for d in {' '.join(directories)}; do [ -d $d ] && find $d -type f -exec sha256sum {{}} +; done; true")
    return {line[66:].strip(): line[:64] for line in out.splitlines() if len(line) > 66 and line[64] == " "}


def sync_runtime(phone, check, stamp):
    """Bring files/rootfs and files/thunks to the state of the build's assets."""
    wanted = {path.relative_to(RUNTIME).as_posix(): path
              for part in ("rootfs", "thunks") for path in (RUNTIME / part).rglob("*") if path.is_file()}
    # The app puts its Steam stub over this one, and that is the right state.
    stub = sha256(ROOT / "app/src/main/assets/guests/libsteam_api_stub.so")

    def differing():
        present = phone_hashes(phone, ("rootfs", "thunks"))
        return [name for name, path in sorted(wanted.items())
                if present.get(name) != sha256(path)
                and not (name.endswith("/libsteam_api.so") and present.get(name) == stub)]

    changed = differing()
    if check:
        return [f"runtime: {name} is missing or old" for name in changed]
    if changed:
        phone.shell(f"am force-stop {PKG}")
        CACHE.mkdir(parents=True, exist_ok=True)
        archive = CACHE / "runtime-update.tar"
        with tarfile.open(archive, "w") as output:
            for name in changed:
                info = output.gettarinfo(wanted[name], name)
                info.mode, info.uid, info.gid, info.uname, info.gname = 0o755, 0, 0, "", ""
                with open(wanted[name], "rb") as stream:
                    output.addfile(info, stream)
        # Replace instead of overwrite: a mapped library must keep its old inode.
        phone.app("rm -f " + " ".join(f"'{name}'" for name in changed))
        phone.extract(archive, ".")
        archive.unlink()
        shown = ", ".join(name.rsplit("/", 1)[1] for name in changed[:6])
        say(f"runtime: {len(changed)} file(s) updated: {shown}{' …' if len(changed) > 6 else ''}")
    else:
        say(f"runtime: up to date ({len(wanted)} files)")
    # The app unpacks its own copy unless this matches the stamp in its APK.
    phone.app(f"printf %s '{stamp}' > runtime.stamp")
    return [f"runtime: {name} could not be updated" for name in (differing() if changed else [])]


def apk_stamp(phone):
    text = phone.shell(f"unzip -p {installed_apk(phone)} assets/runtime/STAMP").strip()
    if not text.startswith("vexa-"):
        raise DeployError("the installed app has no runtime stamp; run the full installation")
    return text


# --- Windows compatibility -------------------------------------------------

def names_of(archive):
    with tarfile.open(archive) as stream:
        return sorted(member.name.removeprefix("./") for member in stream if not member.isdir())


def tools_archive():
    """The tar stage_tools.py makes from the locked Debian packages."""
    work = CACHE / "tools"
    archive, lock = work / "tools.tar", work / TOOLS_LOCK.name
    if not archive.is_file() or not lock.is_file() or lock.read_bytes() != TOOLS_LOCK.read_bytes():
        shutil.rmtree(work / "root", ignore_errors=True)
        work.mkdir(parents=True, exist_ok=True)
        shutil.copy2(TOOLS_LOCK, lock)
        archive.unlink(missing_ok=True)
        say("building the tools from Debian packages")
        subprocess.run([sys.executable, str(ROOT / "scripts/stage_tools.py"), "--work", str(work)],
                       check=True, stdout=subprocess.DEVNULL)
    return archive


def digest(*values):
    return hashlib.sha256(json.dumps(values, sort_keys=True).encode()).hexdigest()[:16]


def components():
    # name, identity, directory under files/, prefix inside the archive, archive builder
    return [("tools", digest(sha256(TOOLS_LOCK)), "tools", "", tools_archive),
            # Games protected by Steam need the client itself, running beside them.
            ("steam-client", digest(steam_client.lock(), steam_client.LAYOUT), steam_client.DIRECTORY, "", steam_client_archive)]


def steam_client_archive():
    try:
        return steam_client.archive(download, CACHE)
    except OSError as error:
        raise DeployError(f"steam-client: {error}") from error


def listing(name, identity, prefix, build):
    """Files the component consists of. Cached, since reading a large tar is slow."""
    cached = CACHE / f"{name}-{identity}.files.json"
    if not cached.is_file():
        CACHE.mkdir(parents=True, exist_ok=True)
        names = [item.removeprefix(prefix) for item in names_of(build())]
        cached.write_text(json.dumps(names), encoding="utf-8")
    return json.loads(cached.read_text(encoding="utf-8"))


def subset(archive, prefix, names):
    """A small tar with only the given files, for repairing an installation."""
    wanted, target = set(names), CACHE / "repair.tar"
    with tarfile.open(archive) as source, tarfile.open(target, "w") as output:
        for member in source:
            name = member.name.removeprefix("./").removeprefix(prefix)
            if not member.isdir() and name in wanted:
                data = source.extractfile(member) if member.isreg() else None
                member.name = name
                output.addfile(member, data)
    return target


def sync_component(phone, component, check):
    name, identity, directory, prefix, build = component
    expected = listing(name, identity, prefix, build)

    def missing():
        out = phone.app(f"[ -d {directory} ] && cd {directory} && find . \\( -type f -o -type l \\); true")
        present = {line[2:] for line in out.splitlines()}
        return [item for item in expected if item not in present]

    stamp = f".vexa-install/{name}"
    installed = phone.app(f"cat {stamp} 2>/dev/null; true").strip()
    gone = missing()
    if check:
        return [f"{name}: {directory}/{item} is missing" for item in gone]
    if len(gone) == len(expected) or (installed and installed != identity):
        say(f"{name}: installing {len(expected)} files")
        phone.shell(f"am force-stop {PKG}")
        phone.app(f"mkdir -p .vexa-install; rm -f {stamp}")
        phone.extract(build(), directory.rsplit("/", 1)[0] if prefix else directory)
        gone = missing()
    elif gone:
        say(f"{name}: restoring {len(gone)} missing file(s)")
        repair = subset(build(), prefix, gone)
        phone.extract(repair, directory)
        repair.unlink()
        gone = missing()
    else:
        say(f"{name}: complete ({len(expected)} files)")
    if not gone:
        phone.app(f"mkdir -p .vexa-install && printf %s {identity} > {stamp}")
    return [f"{name}: {directory}/{item} is missing" for item in gone]


def sync_proton_vexa(phone, check):
    """Bring files/proton-vexa to the state of the Wine tree on this PC, sending only what differs."""
    try:
        collected = proton_vexa.collect(download, CACHE)
    except OSError as error:
        raise DeployError(f"arm64: {error}") from error
    if not collected:
        if "yes" in phone.app(f"[ -s {proton_vexa.DIRECTORY}/VERSION ] && echo yes; true"):
            say("arm64: this PC has no ARM64 Wine, so Proton VEXA was left as it is")
            return []
        return ["arm64: Windows games need Proton VEXA, and this PC has none; build it with scripts/build_proton_vexa.py"]
    files, links = collected
    hashes = proton_vexa.Hashes(CACHE / "proton-vexa-hashes.json")
    wanted = {name: hashes.of(source) for name, source in files.items()}
    hashes.save()
    directory, version = proton_vexa.DIRECTORY, proton_vexa.version(wanted)
    owned = " ".join(proton_vexa.OWNED)

    def state():
        out = phone.app(f"mkdir -p {directory}/lib && cd {directory} && for d in {owned} lib/*; do [ -e $d ] || [ -L $d ] || continue; "
                        "[ $d = lib/wine ] && [ -n \"$seen\" ] && continue; [ $d = lib/wine ] && seen=1; "
                        "find $d -type f -exec sha256sum {} +; find $d -type l -exec stat -c \"L%N\" {} +; done; true")
        present, linked = {}, {}
        for line in out.splitlines():
            if line.startswith("L"):
                name, _, target = line[1:].partition(" -> ")
                linked[name.strip("`'\"")] = target.strip("`'\"")
            elif len(line) > 66 and line[64] == " ":
                present[line[66:].strip()] = line[:64]
        different = [name for name, value in sorted(wanted.items()) if present.get(name) != value]
        different += [name for name, target in sorted(links.items()) if linked.get(name) != target]
        # Files of an earlier Wine build would still be loaded.
        stale = [name for name in (*present, *linked) if name not in wanted and name not in links
                 and name.startswith(tuple(part + "/" for part in proton_vexa.OWNED))]
        return different, stale

    different, stale = state()
    if check:
        return [f"arm64: {directory}/{name} is missing or old" for name in different]
    if different or stale:
        size = sum(len(files[name]) if isinstance(files[name], bytes) else files[name].stat().st_size
                   for name in different if name in files)
        say(f"arm64: updating {len(different)} file(s), {size >> 20} MB")
        phone.shell(f"am force-stop {PKG}")
        CACHE.mkdir(parents=True, exist_ok=True)
        phone.app(f"rm -f {directory}/VERSION")
        gone = [*different, *stale]
        for start in range(0, len(gone), 200):  # Replaced, not overwritten: see sync_runtime.
            phone.app(f"cd {directory} && rm -f " + " ".join(f"\"{name}\"" for name in gone[start:start + 200]))
        if different:
            archive = CACHE / "proton-vexa-update.tar"
            proton_vexa.write_archive(archive, different, files, links)
            phone.extract(archive, directory)
            archive.unlink()
        different, stale = state()
    else:
        say(f"arm64: up to date ({len(wanted)} files)")
    if not different:
        phone.app(f"printf %s {version} > {directory}/VERSION")
    return [f"arm64: {directory}/{name} could not be updated" for name in different]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--apk", type=Path, default=APK)
    parser.add_argument("--runtime-only", action="store_true", help="only push changed guest libraries and thunks")
    parser.add_argument("--arm64-only", action="store_true", help="only bring Proton VEXA up to date")
    parser.add_argument("--no-windows", action="store_true", help="leave out Proton VEXA, the tools and the Steam client")
    parser.add_argument("--check", action="store_true", help="report without changing the phone")
    options = parser.parse_args()
    started = time.time()
    phone = select_phone()
    if not phone:
        return 0
    problems = []
    if options.runtime_only:
        problems += sync_runtime(phone, options.check, apk_stamp(phone))
    elif options.arm64_only:
        problems += sync_proton_vexa(phone, options.check)
    else:
        if not options.apk.is_file():
            raise DeployError(f"{options.apk} does not exist; run gradlew assembleDebug first")
        problems += install_app(phone, options.apk, options.check)
        if installed_apk(phone):
            problems += sync_runtime(phone, options.check, (RUNTIME / "STAMP").read_text(encoding="utf-8").strip())
            if not options.no_windows:
                for component in components():
                    problems += sync_component(phone, component, options.check)
                problems += sync_proton_vexa(phone, options.check)
    if problems:
        for problem in problems[:40]:
            say("MISSING  " + problem)
        raise DeployError(f"{len(problems)} problem(s) on the phone")
    say(f"VEXA on the phone is complete ({time.time() - started:.0f} s)")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except DeployError as error:
        print(f"[deploy] FAILED: {error}", file=sys.stderr, flush=True)
        sys.exit(1)
