#!/usr/bin/env python3
# Poll qVexaThreads until the server dies (guest crash). Dumps every
# snapshot plus the last few thread lists and, if possible, the stack of
# any thread whose RIP is in guest libc/eurotrucks2 range.
import socket, sys, time

HOST, PORT = "localhost", 5099

def csum(d): return f"{sum(d.encode()) % 256:02x}"

s = socket.create_connection((HOST, PORT), timeout=15)
s.settimeout(15)
buf = b""

def read_packet():
    global buf
    while True:
        i = buf.find(b"$")
        if i == -1:
            c = s.recv(65536)
            if not c: return None
            buf = c
            continue
        j = buf.find(b"#", i)
        if j != -1 and len(buf) >= j + 3:
            pkt = buf[i + 1:j].decode(errors="replace")
            buf = buf[j + 3:]
            s.sendall(b"+")
            return pkt
        c = s.recv(65536)
        if not c: return None
        buf += c

def send(p):
    try:
        s.sendall(f"${p}#{csum(p)}".encode())
    except OSError:
        return None
    return read_packet()

send("qSupported:swbreak+;hwbreak+;vContSupported+")
send("QStartNoAckMode")

history = []
t0 = time.time()
for i in range(400):
    r = send("qVexaThreads")
    if r is None:
        print(f"[{time.time()-t0:6.1f}s] server closed connection", flush=True)
        break
    history.append(r)
    if i % 5 == 0:
        print(f"[{time.time()-t0:6.1f}s] snap {i}: {r[:200]}", flush=True)
    time.sleep(1.0)

with open(sys.argv[1] if len(sys.argv) > 1 else "rsp_history.txt", "w") as f:
    for h in history:
        f.write(h + "\n")
print(f"saved {len(history)} snapshots")
