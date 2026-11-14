#!/usr/bin/env python3
"""Pause-free guest thread dump with module-resolved return chains.

Usage: python tools/rsp_wchain.py <maps file> [stack bytes]
Needs `adb forward tcp:5099 localabstract:fexgdb<PID>` and the matching /proc/<PID>/maps copy.
"""
import re
import socket
import sys

maps = []
for line in open(sys.argv[1], errors="replace"):
    m = re.match(r"([0-9a-f]+)-([0-9a-f]+) (\S+) ([0-9a-f]+) \S+ \S+\s*(.*)", line)
    if m:
        maps.append((int(m[1], 16), int(m[2], 16), int(m[4], 16), m[5].strip()))
depth = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x300


def where(addr):
    for lo, hi, off, name in maps:
        if lo <= addr < hi:
            return f"{name.split('/')[-1] or 'anon'}+{off + addr - lo:#x}"
    return None


s = socket.create_connection(("localhost", 5099), timeout=15)
buf = b""


def pkt():
    global buf
    while True:
        i = buf.find(b"$")
        j = buf.find(b"#", i) if i != -1 else -1
        if i != -1 and j != -1 and len(buf) >= j + 3:
            r = buf[i + 1:j].decode(errors="replace")
            buf = buf[j + 3:]
            s.sendall(b"+")
            return r
        buf += s.recv(65536)


def send(p):
    s.sendall(f"${p}#{sum(p.encode()) % 256:02x}".encode())
    return pkt()


for entry in send("qVexaThreads").split(","):
    t = entry.split(":")
    tid, rip, rsp = int(t[0], 16), int(t[1], 16), int(t[2], 16)
    print(f"== tid {tid} rip={where(rip)} rsp={rsp:#x}")
    r = send(f"m{rsp:x},{depth:x}")
    if r.startswith("E"):
        continue
    data = bytes.fromhex(r)
    for k in range(0, len(data), 8):
        w = where(int.from_bytes(data[k:k + 8], "little"))
        if w and not w.startswith("anon"):
            print(f"   +{k:03x} {w}")
