"""Stage paired GL/SDL/OpenAL thunks, preserving the guest rootfs assets."""

import hashlib
import os
import shutil
import struct
import subprocess
import sys
from runtime_copy import copy_payload
import stage_runtime_assets as guest_assets

ROOT = os.path.dirname(os.path.abspath(__file__))
VEXA = os.path.normpath(os.path.join(ROOT, "..", ".."))
RUNTIME = os.path.join(VEXA, "app", "src", "main", "assets", "runtime")
FEX_BUILD = os.environ.get("FEX_BUILD_DIR", os.path.normpath(os.path.join(VEXA, "..", "FEX", "build-android-arm64-ninja")))
THIRD_PARTY = os.path.join(VEXA, "third_party", "install-android-arm64")

# Outputs of scripts/build_x11_fakes.sh that belong in the native rootfs.
X11_SHIMS = (
    "libX11.so.6", "libXcursor.so.1", "libXext.so.6", "libXfixes.so.3", "libXi.so.6", "libXinerama.so.1",
    "libXrandr.so.2", "libXrender.so.1", "libXss.so.1", "libXxf86vm.so.1", "libdbus-1.so.3", "libgbm.so.1",
    "libpulse.so.0", "libpulse-simple.so.0", "libudev.so.1", "libxcb.so.1", "libxkbcommon-x11.so.0",
    "libvexa_evdev.so", "libvexa_glmap.so", "libvexa_memcpy214.so",
)

PAYLOADS = (
    ("x86_64", os.path.join(FEX_BUILD, "Guest", "libVDSO-guest.so"), "thunks/guest/libVDSO-guest.so"),
    ("x86_64", os.path.join(VEXA, "guest-tests", "audio", "libasound.so.2"),
     "rootfs/usr/lib/x86_64-linux-gnu/libasound.so.2"),
    # Every shim comes from the source tree, so a fix there cannot be shadowed
    # by an older copy in the assets. libvexa_evdev and libudev together show
    # each guest one standard Xbox 360 pad.
    *(("x86_64", os.path.join(VEXA, "guest-tests", "x11-fake", name), "rootfs/usr/lib/x86_64-linux-gnu/" + name)
      for name in X11_SHIMS),
    ("x86_64", os.path.join(FEX_BUILD, "Guest", "libopenal-guest.so"), "thunks/guest/libopenal-guest.so"),
    ("aarch64", os.path.join(FEX_BUILD, "HostLibs_64", "libopenal-host.so"), "thunks/host/libopenal-host.so"),
    ("x86_64", os.path.join(FEX_BUILD, "Guest", "libGL-guest.so"), "thunks/guest/libGL-guest.so"),
    ("aarch64", os.path.join(FEX_BUILD, "HostLibs_64", "libGL-host.so"), "thunks/host/libGL-host.so"),
    ("x86_64", os.path.join(FEX_BUILD, "Guest", "libvulkan-guest.so"), "thunks/guest/libvulkan-guest.so"),
    ("aarch64", os.path.join(FEX_BUILD, "HostLibs_64", "libvulkan-host.so"), "thunks/host/libvulkan-host.so"),
    ("x86_64", os.path.join(FEX_BUILD, "Guest", "libSDL3-guest.so"), "thunks/guest/libSDL3-guest.so"),
    (
        "x86_64",
        os.path.join(FEX_BUILD, "Guest", "libSDL3_image-guest.so"),
        "thunks/guest/libSDL3_image-guest.so",
    ),
    ("aarch64", os.path.join(FEX_BUILD, "HostLibs_64", "libSDL3-host.so"), "thunks/host/libSDL3-host.so"),
    (
        "aarch64",
        os.path.join(FEX_BUILD, "HostLibs_64", "libSDL3_image-host.so"),
        "thunks/host/libSDL3_image-host.so",
    ),
    (
        "aarch64",
        os.path.join(THIRD_PARTY, "sdl3", "lib", "libSDL3.so"),
        "thunks/host/libSDL3.so",
    ),
    (
        "aarch64",
        os.path.join(THIRD_PARTY, "sdl3", "lib", "libSDL3.so"),
        "thunks/host/libSDL3.so.1",
    ),
    (
        "aarch64",
        os.path.join(THIRD_PARTY, "sdl3_image", "lib", "libSDL3_image.so"),
        "thunks/host/libSDL3_image.so",
    ),
    ("x86_64", os.path.join(FEX_BUILD, "Guest", "libSDL2-guest.so"), "thunks/guest/libSDL2-guest.so"),
    ("aarch64", os.path.join(FEX_BUILD, "HostLibs_64", "libSDL2-host.so"), "thunks/host/libSDL2-host.so"),
    (
        # Self-copy of the host thunk: satisfies fexldr_init's dlopen("libSDL2.so")
        # and resolves its FEX_SDL2_* exports.
        "aarch64",
        os.path.join(FEX_BUILD, "HostLibs_64", "libSDL2-host.so"),
        "thunks/host/libSDL2.so",
    ),
)

ELF_MACHINES = {"x86_64": (2, 62), "aarch64": (2, 183)}


def machine(path):
    with open(path, "rb") as source:
        header = source.read(20)
    if len(header) != 20 or header[:4] != b"\x7fELF" or header[5] != 1:
        return None
    return header[4], struct.unpack_from("<H", header, 18)[0]


def update_stamp():
    digest = hashlib.sha256()
    for dirpath, dirs, files in os.walk(RUNTIME):
        dirs.sort()
        for name in sorted(files):
            if dirpath == RUNTIME and name == "STAMP":
                continue
            path = os.path.join(dirpath, name)
            relative = os.path.relpath(path, RUNTIME).replace(os.sep, "/")
            digest.update(relative.encode())
            with open(path, "rb") as source:
                for block in iter(lambda: source.read(1024 * 1024), b""):
                    digest.update(block)
    stamp = os.path.join(RUNTIME, "STAMP")
    with open(stamp, "w", encoding="utf-8") as output:
        output.write(f"vexa-graphics-1:{digest.hexdigest()[:16]}\n")


def stage_sdl12(source, directory):
    """SDL 1.2 is a layer over SDL2 and needs its renderer, which the SDL2 thunk
    does not forward. Point it at a private copy of the real SDL2 instead.
    """
    original, private = b"libSDL2-2.0.so.0", b"libVEXA-2.0.so.0"
    with open(source, "rb") as handle:
        data = handle.read()
    if original not in data:
        raise SystemExit(f"{source} does not load {original.decode()}")
    with open(os.path.join(directory, "libSDL-1.2.so.0"), "wb") as handle:
        handle.write(data.replace(original, private))
    copy_payload(guest_assets.find_elf(original.decode()), os.path.join(directory, private.decode()))
    print("staged guest library libSDL-1.2.so.0 with its SDL2", flush=True)


def stage_missing_guest_libraries():
    """Add the guest libraries that stage_runtime_assets lists and the APK lacks.

    Those already there stay as they are, so a normal build never replaces a
    shim, but a library added to the list needs no separate staging step.
    """
    directory = os.path.join(RUNTIME, "rootfs", "usr", "lib", "x86_64-linux-gnu")
    os.makedirs(directory, exist_ok=True)
    missing = []
    for soname in guest_assets.SONAMES:
        destination = os.path.join(directory, soname)
        if os.path.isfile(destination):
            continue
        source = guest_assets.find_elf(soname)
        if source and soname == "libSDL-1.2.so.0":
            stage_sdl12(source, directory)
            continue
        marker = guest_assets.FAKE_LIB_MARKERS.get(soname)
        if source and marker and not guest_assets.has_marker(source, marker):
            source = None
        if not source:
            missing.append(soname)
            continue
        copy_payload(source, destination)
        print(f"staged guest library {soname}", flush=True)
    if missing:
        raise SystemExit("guest libraries missing from the sysroot: " + ", ".join(missing))


def main():
    i386 = None
    if os.environ.get('VEXA_BUILD_32BIT_THUNKS', 'ON') == 'ON':
        import stage_i386_runtime as i386
        i386.payloads()  # Validate before modifying either architecture.
    # Validate every source before modifying assets, including both GL sides.
    for expected_arch, source, relative in PAYLOADS:
        if not os.path.isfile(source):
            raise SystemExit(f"missing thunk payload: {source}")
        if machine(source) != ELF_MACHINES[expected_arch]:
            raise SystemExit(f"unexpected ELF architecture for {source}; expected {expected_arch}")
    os.makedirs(RUNTIME, exist_ok=True)
    for expected_arch, source, relative in PAYLOADS:
        destination = os.path.join(RUNTIME, *relative.split("/"))
        os.makedirs(os.path.dirname(destination), exist_ok=True)
        copy_payload(source, destination)
        print(f"staged {relative}", flush=True)

    stage_missing_guest_libraries()

    nm = os.environ.get('VEXA_GL_NM')
    if i386:
        i386.stage()
        if nm:
            subprocess.run([sys.executable, os.path.join(VEXA, 'scripts', 'stage_gl_runtime.py'),
                            '--build', FEX_BUILD, '--nm', nm], check=True)
        if nm:
            subprocess.run([sys.executable, os.path.join(ROOT, 'check_guest_libraries.py'), nm], check=True)
    update_stamp()
    print("SDL3_THUNKS_READY", flush=True)


if __name__ == "__main__":
    main()
