#!/usr/bin/env python3
# Connect early, find the thread parked in guest libc (rip low bits 553
# per crash signature), then dump its stack + rbp chain while alive.
import socket, sys, time

def csum(d): return f"{sum(d.encode()) % 256:02x}"

def read_packet(s, st):
    while True:
        i = st[0].find(b"$")
        if i == -1:
            c = s.recv(65536)
            if not c: return None
            st[0] = c
            continue
        j = st[0].find(b"#", i)
        if j != -1 and len(st[0]) >= j + 3:
            pkt = st[0][i + 1:j].decode(errors="replace")
            st[0] = st[0][j + 3:]
            s.sendall(b"+")
            return pkt
        c = s.recv(65536)
        if not c: return None
        st[0] += c

def send(s, st, p):
    try:
        s.sendall(f"${p}#{csum(p)}".encode())
    except OSError:
        return None
    return read_packet(s, st)

def rdmem(s, st, addr, n):
    r = send(s, st, f"m{addr:x},{n:x}")
    if not r or r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except ValueError: return None

s = None
t0 = time.time()
while time.time() - t0 < 60:
    try:
        s = socket.create_connection(("localhost", 5099), timeout=2)
        s.settimeout(3)
        st = [b""]
        if send(s, st, "qSupported:swbreak+;hwbreak+;vContSupported+"):
            send(s, st, "QStartNoAckMode")
            break
    except OSError:
        s = None
    time.sleep(0.3)
else:
    sys.exit("never connected")

print(f"[{time.time()-t0:.1f}s] connected", flush=True)

deadline = time.time() + 60
last = None
while time.time() < deadline:
    r = send(s, [b""], "qVexaThreads")
    if r is None:
        print("server gone", flush=True)
        break
    last = r
    # find a thread whose rip ends with 553 (crash signature) or in libc
    target = None
    for fld in r.split(","):
        parts = fld.split(":")
        if len(parts) >= 3 and parts[1].endswith("553") and not parts[1].endswith("14d5f") and not parts[1].endswith("8add") and not parts[1].endswith("cd5"):
            target = parts
            break
    if target:
        tid, rip, rsp = target[0], int(target[1], 16), int(target[2], 16)
        print(f"target tid={tid} rip={rip:x} rsp={rsp:x} extra={target[3:]}", flush=True)
        # stack dump
        st = [b""]
        mem = rdmem(s, st, rsp, 0x400)
        if mem:
            print("stack qwords:")
            for i in range(0, len(mem), 8):
                q = int.from_bytes(mem[i:i+8], "little")
                if 0x10000000 < q < 0x800000000000:
                    print(f"  +{i:04x} {q:016x}", flush=True)
        # walk rbp chain if rbp present (field 4)
        if len(target) >= 5:
            rbp = int(target[4], 16)
            for depth in range(12):
                m = rdmem(s, [b""], rbp, 16)
                if not m or len(m) < 16: break
                nrbp = int.from_bytes(m[:8], "little")
                ret = int.from_bytes(m[8:], "little")
                print(f"frame[{depth}] rbp={rbp:x} ret={ret:x}", flush=True)
                if nrbp <= rbp or nrbp == 0 or ret == 0: break
                rbp = nrbp
        break
    time.sleep(0.2)
print("done")
