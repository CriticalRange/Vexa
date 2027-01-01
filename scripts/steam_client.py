"""Valve's ARM64 Linux Steam client as one tar for the phone, made from Valve's own packages.

deploy.py uses this. scripts/device/steam-arm64.lock.json names every package with its hash, so each
build installs the same client. To pin the client Valve offers now:

  python scripts/steam_client.py --update
"""
from concurrent.futures import ThreadPoolExecutor
import gzip
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import sys
import tarfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / "scripts/device/steam-arm64.lock.json"
DIRECTORY = "steam-arm64"
BASE = "https://client-update.steamstatic.com/"
RUNTIME = re.compile(r"(steamrtarm64/pv-runtime/steam-runtime-steamrt/steamrt3c_platform_[^/]+)/usr-mtree\.txt\.gz")
LAYOUT = 1  # Raise when the same packages give a different tar.


def lock():
    return json.loads(LOCK.read_text(encoding="utf-8"))


def unescape(text):
    """mtree writes unusual bytes as backslash and three octal digits."""
    raw = re.sub(rb"\\([0-7]{3})", lambda match: bytes([int(match[1], 8)]), text.encode("utf-8"))
    return raw.decode("utf-8")


def runtime_additions(listing, files, present):
    """Links and files that Valve's launcher would create from its file list: (name, link target or None, copied from)."""
    for line in listing.splitlines():
        if not line.startswith("./"):
            continue
        path, *rest = line.split()
        fields = dict(item.split("=", 1) for item in rest if "=" in item)
        name = f"{files}/{unescape(path[2:])}"
        if fields.get("type") == "link":
            yield name, unescape(fields["link"]), None
        elif fields.get("type") == "file" and name not in present:
            source = f"{files}/{unescape(fields.get('contents', path)).removeprefix('./')}"
            if source in present:
                yield name, None, source
            elif fields.get("size") == "0":
                yield name, None, None
            else:
                raise OSError(f"the Steam runtime lacks {name}")


def build(packages, target):
    partial = target.with_suffix(".part")
    present, small, runtime, listing = set(), {}, None, None
    # GNU format: the phone's tar reads long names in it.
    with tarfile.open(partial, "w", format=tarfile.GNU_FORMAT) as output:
        def add(name, data=b"", link=None, mode=0o644):
            info = tarfile.TarInfo(name)
            if link is not None:
                info.type, info.linkname = tarfile.SYMTYPE, link
                output.addfile(info)
            else:
                info.size, info.mode = len(data), mode
                output.addfile(info, io.BytesIO(data))
            present.add(name)

        for package in packages:
            with zipfile.ZipFile(package) as source:
                for item in source.infolist():
                    path = PurePosixPath(item.filename.replace("\\", "/"))
                    if path.is_absolute() or ".." in path.parts:
                        raise OSError(f"unsafe name in {package.name}: {item.filename}")
                    if item.is_dir() or str(path) in present:
                        continue
                    data, mode = source.read(item), item.external_attr >> 16
                    if mode & 0o170000 == 0o120000:
                        add(str(path), link=data.decode())
                        continue
                    executable = data[:4] == b"\x7fELF" or data[:2] == b"#!" or mode & 0o111
                    add(str(path), data, mode=0o755 if executable else 0o644)
                    if len(data) < 1 << 16 and path.suffix == ".bin":
                        small[str(path)] = data
                    if match := RUNTIME.fullmatch(str(path)):
                        runtime, listing = match[1], gzip.decompress(data).decode("utf-8")
        if not runtime:
            raise OSError("the Steam packages contain no runtime")
        for name, link, source in list(runtime_additions(listing, f"{runtime}/files", present)):
            add(name, small[source] if source else b"", link)
        add("rt", link=f"{runtime}/files")
    os.replace(partial, target)
    return target


def archive(download, cache):
    """download(url, path, sha256) fetches one package. Returns the tar."""
    config = lock()
    target = cache / f"steam-arm64-{config['version']}-{LAYOUT}.tar"
    if target.is_file():
        return target
    cache.mkdir(parents=True, exist_ok=True)
    # An earlier manual download is as good: download() checks the hash either way.
    local = ROOT.parent / "VEXA-Downloads/steam-client-arm64/zips"

    def fetch(item):
        at = local if (local / item["file"]).is_file() else cache / "steam-arm64"
        return download(BASE + item["file"], at / item["file"], item["sha256"])

    with ThreadPoolExecutor(4) as pool:
        packages = list(pool.map(fetch, config["packages"]))
    return build(packages, target)


def parse_manifest(text):
    version = re.search(r'"version"\s+"(\d+)"', text)[1]
    packages = []
    for block in re.findall(r"\{([^{}]*)\}", text):
        fields = dict(re.findall(r'"([^"]+)"\s+"([^"]*)"', block))
        if "file" not in fields:
            continue
        if not re.fullmatch(r"[\w.\-]+", fields["file"]) or not re.fullmatch(r"[0-9a-f]{64}", fields.get("sha2", "").lower()):
            raise SystemExit("Valve's manifest has an entry this script does not understand")
        packages.append({"file": fields["file"], "size": int(fields["size"]), "sha256": fields["sha2"].lower()})
    return {"version": version, "packages": sorted(packages, key=lambda item: item["file"])}


if __name__ == "__main__":
    if sys.argv[1:2] == ["--update"]:
        if len(sys.argv) > 2:
            text = Path(sys.argv[2]).read_text(encoding="utf-8")
        else:
            with urllib.request.urlopen(BASE + "steam_client_linuxarm64", timeout=60) as response:
                text = response.read().decode("utf-8")
        new = parse_manifest(text)
        LOCK.write_text(json.dumps(new, indent=1) + "\n", encoding="utf-8", newline="\n")
        print(f"Steam client {new['version']}: {len(new['packages'])} packages, {sum(p['size'] for p in new['packages']) >> 20} MB")
    else:
        print(__doc__)
