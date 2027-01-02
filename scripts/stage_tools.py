#!/usr/bin/env python3
"""Build files/tools: the small Debian system VEXA itself runs under FEX.

  python scripts/stage_tools.py --work third_party/device-runtime/tools

It has Python 3.11 for the Epic tools and the keyboard data of the X server, nothing for games. deploy.py
calls this. The packages come from Debian bookworm/main over HTTPS and are pinned by version and SHA256 in
debian-bookworm-tools.lock.json; --resolve pins the current versions instead (needs a new --work).
Packages are only unpacked: their scripts never run. Repository signatures are not checked.

tools.tar keeps Unix modes and links for the phone. The root directory beside it has copies instead of links,
for looking at on Windows.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import json
import lzma
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import tarfile
import urllib.request


MIRROR = "https://deb.debian.org/debian/"
INDEX = MIRROR + "dists/bookworm/main/binary-amd64/Packages.xz"
# Exactly these: their dependencies would bring Perl, dpkg and a login system.
PACKAGES = """python3.11 python3.11-minimal libpython3.11-minimal libpython3.11-stdlib libc6 libgcc-s1 libstdc++6
zlib1g libssl3 libffi8 libexpat1 libbz2-1.0 liblzma5 libsqlite3-0 libuuid1 libcrypt1 libdb5.3 libtinfo6
libncursesw6 libreadline8 media-types xkb-data""".split()
EXCLUDED = ("usr/share/man/", "usr/share/info/", "lib/systemd/system/",
            "usr/lib/systemd/system/", "lib/systemd/user/", "usr/lib/systemd/user/")


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def fetch(url, path, expected=None):
    if path.is_file() and (expected is None or sha256(path) == expected):
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(path.suffix + ".part")
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=90) as response, temporary.open("wb") as output:
                shutil.copyfileobj(response, output)
            if expected and sha256(temporary) != expected:
                raise ValueError(f"SHA256 mismatch: {url}")
            temporary.replace(path)
            return path
        except (OSError, ValueError):
            if attempt == 2:
                raise
    raise AssertionError("unreachable")


def parse_packages(text, architecture="amd64"):
    packages = {}
    for stanza in text.split("\n\n"):
        fields = {}
        key = None
        for line in stanza.splitlines():
            if line.startswith(" ") and key:
                fields[key] += " " + line.strip()
            elif ": " in line:
                key, value = line.split(": ", 1)
                fields[key] = value
        if "Filename" in fields and fields.get("Architecture") in (architecture, "all"):
            packages[fields["Package"]] = fields
    return packages


def deb_data(path):
    with path.open("rb") as stream:
        if stream.read(8) != b"!<arch>\n":
            raise ValueError(f"not a Debian ar archive: {path}")
        while header := stream.read(60):
            if len(header) != 60 or header[58:] != b"`\n":
                raise ValueError(f"invalid ar header: {path}")
            name = header[:16].decode("ascii").strip().rstrip("/")
            size = int(header[48:58])
            payload = stream.read(size)
            if len(payload) != size:
                raise ValueError(f"truncated ar member: {path}")
            if size % 2:
                stream.read(1)
            if name.startswith("data.tar"):
                return payload
    raise ValueError(f"no data.tar member in {path}")


def clean_name(name):
    path = PurePosixPath(name)
    if path.is_absolute() or ".." in path.parts or "\\" in name or ":" in name:
        raise ValueError(f"unsafe archive path: {name}")
    return path.as_posix().removeprefix("./")


def unpack(path, root, members):
    with tarfile.open(fileobj=io.BytesIO(deb_data(path)), mode="r:*") as archive:
        for member in archive:
            if member.name.lstrip("./").startswith(EXCLUDED):
                continue
            name = clean_name(member.name)
            if name in ("", "."):
                continue
            if not (member.isdir() or member.isfile() or member.issym() or member.islnk()):
                continue  # Package special devices cannot be recreated in app storage.
            member.name = name
            if member.islnk():
                member.linkname = clean_name(member.linkname)
            destination = root / name
            if member.isdir():
                destination.mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                destination.parent.mkdir(parents=True, exist_ok=True)
                with archive.extractfile(member) as source, destination.open("wb") as output:
                    shutil.copyfileobj(source, output)
                os.chmod(destination, member.mode & 0o777)
            members[name] = member


def resolve_link(name, members):
    current = list(PurePosixPath(name).parts)
    resolved = []
    count = 0
    while current:
        part = current.pop(0)
        if part in ("/", ".", ""):
            continue
        if part == "..":
            if not resolved:
                raise ValueError(f"link escapes rootfs: {name}")
            resolved.pop()
            continue
        key = "/".join(resolved + [part])
        entry = members.get(key)
        if entry and (entry.issym() or entry.islnk()):
            count += 1
            if count > 40:
                raise ValueError(f"cyclic rootfs link: {name}")
            if entry.islnk() or entry.linkname.startswith("/"):
                resolved = []
            current = list(PurePosixPath(entry.linkname).parts) + current
        else:
            resolved.append(part)
    return "/".join(resolved)


def stage_ca_bundle(root, members):
    # ca-certificates normally creates this in its maintainer script. We only
    # extract packages, so create the bundle from the shipped public roots.
    certificates = sorted((root / "usr/share/ca-certificates/mozilla").glob("*.crt"))
    if not certificates:
        return
    payload = b"\n".join(path.read_bytes() for path in certificates)
    name = "etc/ssl/certs/ca-certificates.crt"
    destination = root / name
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(payload)
    member = tarfile.TarInfo(name)
    member.mode = 0o644
    member.size = len(payload)
    members[name] = member


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", type=Path, required=True, help="isolated build/cache directory")
    parser.add_argument("--resolve", action="store_true", help="resolve fresh package index (existing rootfs is refused)")
    args = parser.parse_args()
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    lock_path = work / "debian-bookworm-tools.lock.json"
    root = work / "root"
    if root.exists():
        parser.error(f"refusing to overwrite existing rootfs: {root}; use a new --work directory")
    if args.resolve or not lock_path.exists():
        index_path = fetch(INDEX, work / "Packages.xz")
        index = parse_packages(lzma.decompress(index_path.read_bytes()).decode("utf-8"))
        packages = [index[name] for name in PACKAGES]
        lock = {"schema_version": 1, "distribution": "Debian bookworm", "architecture": "amd64",
                "index_url": INDEX, "index_sha256": sha256(index_path), "transport": "HTTPS",
                "signature_verified": False, "seeds": PACKAGES,
                "packages": [{key: package[key] for key in ("Package", "Version", "Architecture", "Filename", "SHA256", "Size")}
                             for package in packages]}
        lock_path.write_text(json.dumps(lock, indent=2) + "\n", encoding="utf-8")
    else:
        lock = json.loads(lock_path.read_text(encoding="utf-8"))
        if lock.get("schema_version") != 1 or lock.get("architecture") != "amd64":
            parser.error("unsupported lock schema/architecture")
    packages = lock["packages"]
    print(f"Locked {len(packages)} packages, {sum(int(p['Size']) for p in packages) / 1048576:.1f} MiB compressed", flush=True)

    def download(package):
        relative = clean_name(package["Filename"])
        if not relative.startswith("pool/"):
            raise ValueError("package path must be under Debian pool/")
        path = fetch(MIRROR + relative, work / "debs" / PurePosixPath(relative).name, package["SHA256"])
        print("verified " + package["Package"] + " " + package["Version"], flush=True)
        return path

    with ThreadPoolExecutor(max_workers=8) as pool:
        archives = list(pool.map(download, packages))
    root.mkdir()
    members = {}
    for package, archive in zip(packages, archives):
        unpack(archive, root, members)
        print("extracted " + package["Package"], flush=True)
    stage_ca_bundle(root, members)
    # Writable runtime directories are real directories in the deployment tar.
    for name, mode in (("tmp", 0o1777), ("run", 0o755), ("root", 0o700), ("proc", 0o755), ("dev", 0o755)):
        (root / name).mkdir(exist_ok=True)
        if name not in members:
            info = tarfile.TarInfo(name)
            info.type = tarfile.DIRTYPE
            info.mode = mode
            members[name] = info
    links = {}
    unresolved = []
    for name, member in list(members.items()):
        if member.issym() or member.islnk():
            target = resolve_link(name, members)
            links[name] = {"target": member.linkname, "resolved": target,
                           "type": "hardlink" if member.islnk() else "symlink"}
            source, destination = root / target, root / name
            if source.is_file():
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, destination)
            elif source.is_dir():
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copytree(source, destination, dirs_exist_ok=True)
            else:
                unresolved.append(name)
    (work / "rootfs-links.json").write_text(json.dumps(links, indent=2) + "\n", encoding="utf-8")
    output = work / "tools.tar"
    with tarfile.open(output, "w", format=tarfile.PAX_FORMAT) as archive:
        for name, member in sorted(members.items(), key=lambda item: (
                0 if item[1].isdir() else 2 if item[1].islnk() else 1,
                item[0].count("/"), item[0])):
            member.uid = member.gid = 0
            member.uname = member.gname = "root"
            member.mtime = 0
            member.pax_headers = {}
            if member.islnk():
                target = resolve_link(name, members)
                rel = os.path.relpath(target, PurePosixPath(name).parent.as_posix()).replace("\\", "/")
                member.type = tarfile.SYMTYPE
                member.linkname = rel
                member.size = 0
            if member.isfile():
                with (root / name).open("rb") as stream:
                    archive.addfile(member, stream)
            else:
                archive.addfile(member)
    report = {"rootfs": str(root), "archive": str(output), "archive_sha256": sha256(output),
              "package_count": len(packages), "file_count": len(members), "unresolved_symlinks": unresolved,
              "maintainer_scripts_executed": False, "device_runtime_validated": False,
              "excluded_prefixes": list(EXCLUDED),
              "lock_sha256": sha256(lock_path)}
    (work / "staging-report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2), flush=True)


if __name__ == "__main__":
    main()
