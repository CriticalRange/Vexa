#!/usr/bin/env python3
# Race the guest crash: connect the instant the gdbserver comes up and
# poll qVexaThreads as fast as possible, saving every snapshot.
import socket, sys, time, subprocess

def csum(d): return f"{sum(d.encode()) % 256:02x}"

def read_packet(s, state):
    while True:
        i = state[0].find(b"$")
        if i == -1:
            c = s.recv(65536)
            if not c: return None
            state[0] = c
            continue
        j = state[0].find(b"#", i)
        if j != -1 and len(state[0]) >= j + 3:
            pkt = state[0][i + 1:j].decode(errors="replace")
            state[0] = state[0][j + 3:]
            s.sendall(b"+")
            return pkt
        c = s.recv(65536)
        if not c: return None
        state[0] += c

def send(s, state, p):
    try:
        s.sendall(f"${p}#{csum(p)}".encode())
    except OSError:
        return None
    return read_packet(s, state)

# retry connect until server accepts and stays
s = None
t0 = time.time()
while time.time() - t0 < 60:
    try:
        s = socket.create_connection(("localhost", 5099), timeout=2)
        s.settimeout(2)
        state = [b""]
        r = send(s, state, "qSupported:swbreak+;hwbreak+;vContSupported+")
        if r:
            print(f"[{time.time()-t0:5.1f}s] connected, qSupported={r[:80]}", flush=True)
            send(s, state, "QStartNoAckMode")
            break
    except OSError:
        s = None
    time.sleep(0.3)
else:
    sys.exit("never connected")

snaps = []
while True:
    try:
        r = send(s, state, "qVexaThreads")
    except OSError:
        r = None
    if r is None:
        print(f"[{time.time()-t0:5.1f}s] server gone after {len(snaps)} snaps", flush=True)
        break
    snaps.append((time.time() - t0, r))
    time.sleep(0.15)

with open(sys.argv[1], "w") as f:
    for t, r in snaps:
        f.write(f"{t:.2f} {r}\n")
print(f"saved {len(snaps)}")
