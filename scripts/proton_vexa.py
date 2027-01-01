"""Files of Proton VEXA (native ARM64 Wine) for the phone: files/proton-vexa.

Used by deploy.py. Everything is taken from the PC:

  Wine    a directory with bin/wineserver, lib/wine/{aarch64-unix,aarch64-windows,i386-windows} and
          share/wine. Set VEXA_WINE_TREE, or vexa.wineTree in local.properties; otherwise the folder
          VEXA-Downloads/proton-arm64ec/pkg beside this checkout is used. Changing it to another
          build replaces only the files that differ.
  FEX     <tree>/fex/*.dll, or else the build folders beside the tree.
  DXVK    the app's own builds in app/src/main/assets/compat/dxvk; for arm64ec also <tree>/dxvk/arm64ec
          or the build folder beside the tree.
  X11     libX11, freetype, fontconfig and what they need, from the packages in
          device/proton-vexa.lock.json.

Libraries of VEXA's own (Vulkan, sound, controllers) are in the APK; the app links to them.
"""
import hashlib
import io
import json
import os
from pathlib import Path
import re
import tarfile

ROOT = Path(__file__).resolve().parents[1]
DOWNLOADS = ROOT.parent / "VEXA-Downloads"
DXVK = ROOT / "app/src/main/assets/compat/dxvk"
LOCK = ROOT / "scripts/device/proton-vexa.lock.json"
DIRECTORY = "proton-vexa"
PACKAGE = "com.critical.vexaemulator"
# Parts that belong to this script; the rest of the folder (tmp, links to the APK) is the app's.
OWNED = ("bin", "lib/wine", "share", "etc", "fex", "dxvk")
PREFIX = "data/data/com.termux/files/usr/"
# Wine opens these by name; everything else in the packages is left out.
LIBRARIES = re.compile(r"lib/(libX11|libxcb|libXau|libXdmcp|libXext|libXfixes|libXcursor|libXi|libXrandr|libXrender|"
                       r"libandroid-support|libfreetype|libfontconfig|libpng16|libbrotlidec|libbrotlicommon)\.so$"
                       r"|lib/(libexpat\.so\.1|libz\.so\.1|libbz2\.so\.1\.0)[.0-9]*$")
SHARED = re.compile(r"share/X11/(locale/|XKeysymDB|XErrorDB|Xcms\.txt)|share/fonts/|share/fontconfig/|etc/fonts/|"
                    r"share/doc/[^/]+/(copyright|LICENSE|COPYING)[^/]*$|share/LICENSES/")


def setting(name, prop):
    if os.environ.get(name):
        return Path(os.environ[name])
    properties = ROOT / "local.properties"
    if properties.is_file():
        for line in properties.read_text(encoding="utf-8", errors="replace").splitlines():
            key, _, value = line.partition("=")
            if key.strip() == prop and value.strip():
                return Path(value.strip().replace("\\:", ":").replace("\\\\", "/"))
    return None


def wine_tree():
    """The Wine directory, or None when this PC has none."""
    chosen = setting("VEXA_WINE_TREE", "vexa.wineTree")
    tree = chosen or DOWNLOADS / "proton-arm64ec/pkg"
    if (tree / "bin/wineserver").is_file() and (tree / "lib/wine/aarch64-unix/wine").is_file():
        return tree
    if chosen:
        raise OSError(f"{tree} is not an ARM64 Wine: bin/wineserver or lib/wine/aarch64-unix/wine is missing")
    return None


def first(*candidates):
    return next((path for path in candidates if path.is_file()), None)


def deb_members(path):
    """(name, TarInfo, data) of a Debian package's files."""
    raw = path.read_bytes()
    if raw[:8] != b"!<arch>\n":
        raise OSError(f"{path} is not a Debian package")
    offset = 8
    while offset < len(raw):
        name, size = raw[offset:offset + 16].decode().strip().rstrip("/"), int(raw[offset + 48:offset + 58])
        if name.startswith("data.tar"):
            with tarfile.open(fileobj=io.BytesIO(raw[offset + 60:offset + 60 + size])) as archive:
                for member in archive:
                    data = archive.extractfile(member).read() if member.isreg() else None
                    yield member.name.removeprefix("./").removeprefix(PREFIX), member, data
        offset += 60 + size + (size & 1)


def collect(download, cache):
    """({name: Path or bytes}, {link: target}), or None without a Wine tree."""
    tree = wine_tree()
    if not tree:
        return None
    files, links = {}, {"bin/wine": "../lib/wine/aarch64-unix/wine", "bin/wineboot": "wine", "bin/winepath": "wine"}
    for part in ("bin/wineserver", "lib/wine", "share/wine"):
        base = tree / part
        for path in [base] if base.is_file() else base.rglob("*"):
            name = path.relative_to(tree).as_posix()
            if path.is_file() and path.suffix not in (".a", ".def", ".debug") and name not in links:
                files[name] = path
    for path in tree.glob("[CL][OI][PC]*"):  # COPYING, LICENSE
        if path.is_file():
            files[f"share/licenses/wine/{path.name}"] = path
    for name, folder in (("libarm64ecfex.dll", "build-fex-arm64ec"), ("libwow64fex.dll", "build-fex-wow64")):
        source = first(tree / "fex" / name, tree.parent / folder / "Bin" / name)
        if not source:
            raise OSError(f"the FEX module {name} was not found beside {tree}")
        files[f"fex/{name}"] = source
    for arch, folders in (("arm64ec", [DXVK / "arm64ec", tree / "dxvk/arm64ec", ROOT / "build/dxvk-arm64ec",
                                       tree.parent / "build-dxvk-arm64ec/bin"]), ("i386", [DXVK / "i386"])):
        # All from one folder: the DLLs of one DXVK build belong together.
        folder = next((item for item in folders if (item / "d3d11.dll").is_file() and (item / "dxgi.dll").is_file()), None)
        if not folder:
            raise OSError(f"no {arch} DXVK with d3d11.dll and dxgi.dll was found")
        for path in folder.glob("*.dll"):
            files[f"dxvk/{arch}/{path.name}"] = path
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    for package in lock["packages"]:
        name = package["file"].rsplit("/", 1)[1]
        archive = download(lock["repository"] + package["file"], cache / "termux" / name, package["sha256"])
        for member_name, member, data in deb_members(archive):
            if not (LIBRARIES.match(member_name) or SHARED.match(member_name)):
                continue
            if member.issym():
                links[member_name] = member.linkname
            elif member.isreg():
                if member_name == "etc/fonts/fonts.conf":
                    # Wine looks each font up by this name itself, and crashes when it cannot find it.
                    data = data.replace(("/" + PREFIX).encode(), f"/data/data/{PACKAGE}/files/{DIRECTORY}/".encode())
                files[member_name] = data
    return files, links


class Hashes:
    """SHA-256 of files on the PC, remembered by size and time since the tree has 800 MB."""

    def __init__(self, path):
        self.path = path
        try:
            self.known = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            self.known = {}
        self.used = {}

    def of(self, source):
        if isinstance(source, bytes):
            return hashlib.sha256(source).hexdigest()
        info = source.stat()
        key = f"{source}|{info.st_size}|{info.st_mtime_ns}"
        value = self.known.get(key)
        if not value:
            with open(source, "rb") as stream:
                value = hashlib.file_digest(stream, "sha256").hexdigest()
        self.used[key] = value
        return value

    def save(self):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.path.write_text(json.dumps(self.used), encoding="utf-8")


def version(wanted):
    """Changes when Wine itself does; the app then brings each prefix up to date."""
    wine = sorted((name, digest) for name, digest in wanted.items() if name.startswith(("lib/wine/", "share/wine/")))
    return hashlib.sha256(json.dumps(wine).encode()).hexdigest()[:16]


def write_archive(path, names, files, links):
    with tarfile.open(path, "w") as output:
        for name in names:
            info = tarfile.TarInfo(name)
            if name in links:
                info.type, info.linkname = tarfile.SYMTYPE, links[name]
                output.addfile(info)
                continue
            source = files[name]
            data = source if isinstance(source, bytes) else None
            info.size, info.mode = len(data) if data is not None else source.stat().st_size, 0o755
            # The app compares DXVK in a prefix by time, so a new build must look new.
            info.mtime = 0 if data is not None else int(source.stat().st_mtime)
            with io.BytesIO(data) if data is not None else open(source, "rb") as stream:
                output.addfile(info, stream)
