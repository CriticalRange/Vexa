"""Avoid truncating unchanged or mapped APK inputs during repeated builds."""
import os
from pathlib import Path
import shutil
import tempfile


def copy_payload(source, destination):
    source, destination = Path(source), Path(destination)
    if destination.is_file() and source.stat().st_size == destination.stat().st_size:
        with source.open('rb') as left, destination.open('rb') as right:
            while True:
                chunk = left.read(1024 * 1024)
                if chunk != right.read(1024 * 1024):
                    break
                if not chunk:
                    return False
    destination.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix=destination.name + '.', suffix='.tmp', dir=destination.parent)
    os.close(fd)
    try:
        shutil.copy2(source, temporary)
        os.replace(temporary, destination)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)
    return True
