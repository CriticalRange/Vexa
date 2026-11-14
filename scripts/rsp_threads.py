#!/usr/bin/env python3
# Safe guest-thread probe: qVexaThreads only (no TM.Pause), plus optional
# stack read via m<rsp>,N for one chosen tid.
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
    if r.startswith("E"):
        return None
    try:
        return bytes.fromhex(r)
    except Exception:
        return None

threads = send("qVexaThreads")
print("threads:", threads)
entries = [e for e in threads.split(",") if ":" in e]
parsed = []
for e in entries:
    t = e.split(":")
    if len(t) >= 3:
        parsed.append((int(t[0], 16) if t[0].startswith("0x") else int(t[0]),
                        int(t[1], 16), int(t[2], 16)))
print(f"{len(parsed)} threads")
for tid, rip, rsp in parsed:
    print(f"tid={tid} rip={rip:#x} rsp={rsp:#x}")

if len(sys.argv) > 1:
    target = int(sys.argv[1])
    for tid, rip, rsp in parsed:
        if tid == target:
            stk = read_mem(rsp, 0x400)
            if stk:
                print("stack qwords:")
                for i in range(0, len(stk), 8):
                    print(f"  +{i:03x}: {int.from_bytes(stk[i:i+8],'little'):#x}")
s.close()
