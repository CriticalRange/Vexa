"""Validate and package the paired i386/Android Vulkan bridge."""
import argparse
import hashlib
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'guest-tests/graphics'))
from runtime_copy import copy_payload
from stage_sdl3_thunks import update_stamp
from stage_i386_runtime import write_vulkan_audit


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'third_party/FEX/build-android-arm64-ninja')
    args = parser.parse_args()
    runtime = ROOT / 'app/src/main/assets/runtime'
    plan = [('Guest_32/libvulkan-guest.so', 'guest_32/libvulkan-guest.so', 1, 3),
            ('HostLibs_32/libvulkan-host.so', 'host_32/libvulkan-host.so', 2, 183)]
    records = []
    for source, target, elf_class, machine in plan:
        payload = (args.build / source).read_bytes()
        if payload[:6] != b'\x7fELF' + bytes([elf_class, 1]) or struct.unpack_from('<H', payload, 18)[0] != machine:
            raise SystemExit(f'Wrong ELF ABI: {source}; no assets changed')
        records.append({'file': target, 'sha256': hashlib.sha256(payload).hexdigest()})
    for (source, target, _, _), record in zip(plan, records):
        destination = runtime / 'thunks' / target
        destination.parent.mkdir(parents=True, exist_ok=True)
        copy_payload(args.build / source, destination)
        print(target, record['sha256'])
    write_vulkan_audit(args.build)
    update_stamp()


if __name__ == '__main__':
    main()
