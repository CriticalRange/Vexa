#!/usr/bin/env python3
# qVexaThreads + per-tid stack read, symbolized against a maps file.
# usage: rsp_stack.py maps.txt <tid_hex> [<tid_hex>...]
import socket, sys

HOST, PORT = "localhost", 5099
def csum(d): return f"{sum(d.encode()) % 256:02x}"
s = socket.create_connection((HOST, PORT), timeout=15)
s.settimeout(15)
buf = b""
def pkt():
    global buf
    while True:
        i = buf.find(b"$")
        if i == -1:
            buf = b""
            buf += s.recv(65536)
            continue
        j = buf.find(b"#", i)
        if j != -1 and len(buf) >= j + 3:
            r = buf[i + 1:j].decode(errors="replace")
            buf = buf[j + 3:]
            s.sendall(b"+")
            return r
        buf += s.recv(65536)
def send(p):
    s.sendall(f"${p}#{csum(p)}".encode())
    return pkt()
def read_mem(addr, length):
    r = send(f"m{addr:x},{length:x}")
    if r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except Exception: return None

maps = []
for line in open(sys.argv[1], errors="replace"):
    f = line.split()
    if len(f) >= 6 and "x" in f[1]:
        lo, hi = (int(x, 16) for x in f[0].split("-"))
        maps.append((lo, hi, int(f[2], 16), f[5]))
def sym(addr):
    best = None
    for lo, hi, off, name in maps:
        if lo <= addr < hi and (best is None or lo > best[0]):
            best = (lo, hi, off, name)
    if best:
        lo, hi, off, name = best
        return f"{name}+fileoff:{addr - lo + off:#x} (va+{addr - lo:#x})"
    return "?"

threads = send("qVexaThreads")
wanted = {int(t, 16) for t in sys.argv[2:]}
for e in threads.split(","):
    t = e.split(":")
    if len(t) < 3: continue
    tid = int(t[0], 16)
    if tid not in wanted: continue
    rip, rsp = int(t[1], 16), int(t[2], 16)
    print(f"== tid={tid:#x} rip={rip:#x} {sym(rip)}")
    stk = read_mem(rsp, 0x400)
    if not stk:
        print("   <stack unreadable>")
        continue
    for i in range(0, len(stk), 8):
        q = int.from_bytes(stk[i:i + 8], "little")
        if 0x400000 <= q <= 0x8000000000:
            print(f"   +{i:03x} {q:#x} {sym(q)}")
s.close()
