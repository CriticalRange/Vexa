"""Version-pinned CEF compatibility for the Epic GTA V prefix.

Only browser allocation, sampling and rendering settings are changed. No game,
Social Club authentication code, credentials or entitlement results are changed.
Recipe reference: https://github.com/tarikbc/gtav-android/blob/main/docs/how-it-works/CEF-PATCHES.md
The shipped file is unsigned and differs from the file hashed by that reference;
its instructions, feature-name pointer and strings were independently checked.
"""
import hashlib
import os
from pathlib import Path
import shutil
import stat
import tempfile

APP_ID = "9d2d0eb64d5c44529cece33fe2a46482"
COMPAT_ID = "epic-3c64657e8b54fe2f45e767a5440f676e"
STOCK_SHA256 = "4a657e4c2e521278cb1c276e270b796284ebd12d4365bb26fe4d40bb4ffed2b1"
PATCHED_SHA256 = "1a562f602bda9b32dc496d98b7c5dfc14e3ec501ed3e8cb64e3626f5ea031290"
PATCHES = (
    (0xB4A3BA, b"\x83\xf9\x28", b"\x83\xf9\x20"),
    (0xD790F12, b"tmmon64.dll\0", b"ntdll.dll\0\0\0"),
    (0xE471A08, bytes.fromhex("6ba38e8d01000000"), bytes.fromhex("c402028d01000000")),
    (0xD1DD2DD, b"disable-gpu" + bytes(8), b"disable-pinch" + bytes(6)),
)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def _private_file(path, prefix):
    if path.is_symlink() or not path.resolve().is_relative_to(prefix):
        raise ValueError("Rockstar CEF path must remain inside its game prefix")


def _copy_checked(source, destination, expected, patches=()):
    """Stage, verify and atomically publish; retain the existing file on failure."""
    fd, name = tempfile.mkstemp(prefix=".vexa-cef-", dir=destination.parent)
    temporary = Path(name)
    try:
        with os.fdopen(fd, "w+b") as output, source.open("rb") as original:
            shutil.copyfileobj(original, output, 1024 * 1024)
            for offset, before, after in patches:
                if len(before) != len(after):
                    raise ValueError("CEF compatibility must preserve file size")
                output.seek(offset)
                if output.read(len(before)) != before:
                    raise ValueError("CEF compatibility instruction does not match")
                output.seek(offset)
                output.write(after)
            output.flush()
            os.fsync(output.fileno())
        if digest(temporary) != expected:
            raise ValueError("CEF compatibility output hash does not match")
        temporary.chmod(stat.S_IMODE(source.stat().st_mode))
        os.replace(temporary, destination)
    finally:
        temporary.unlink(missing_ok=True)


def prepare(data):
    data = Path(data).resolve()
    if data.name != COMPAT_ID or data.parent.name != "compatdata-vexa":
        raise ValueError("Rockstar CEF compatibility requires the GTA Epic prefix")
    target = data / "pfx/drive_c/Program Files/Rockstar Games/Social Club/libcef.dll"
    _private_file(target, data)
    if not target.is_file():
        return {"state": "not-installed"}
    current = digest(target)
    backup = target.with_name("libcef.dll.vexa-original")
    _private_file(backup, data)
    if current == PATCHED_SHA256:
        return {"state": "already-compatible", "sha256": current}
    if current != STOCK_SHA256:
        # A vendor update may already work; never apply old offsets to it.
        return {"state": "unsupported-version", "sha256": current}
    if backup.exists():
        if not backup.is_file() or digest(backup) != STOCK_SHA256:
            raise ValueError("Preserved Rockstar CEF original does not match")
    else:
        _copy_checked(target, backup, STOCK_SHA256)
    _copy_checked(target, target, PATCHED_SHA256, PATCHES)
    return {"state": "prepared", "sha256": PATCHED_SHA256}
