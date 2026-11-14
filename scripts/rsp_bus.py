#!/usr/bin/env python3
# Catch the fatal SIGBUS live: relaunch ets2, forward fexgdb, connect,
# intercept all signals via QPassSignals (empty list => nothing passed),
# then wait for a stop packet. On stop, dump guest regs + stack of the
# faulting thread.
import socket, sys, time, subprocess

ADB = ["adb", "-s", "TSORX4OB45L779WO"]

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

def rdmem(s, addr, n):
    st = [b""]
    r = send(s, st, f"m{addr:x},{n:x}")
    if not r or r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except ValueError: return None

subprocess.run(ADB + ["shell", "am", "force-stop", "com.critical.vexaemulator"])
time.sleep(0.8)
subprocess.run(ADB + ["shell", "am", "start", "-n", "com.critical.vexaemulator/.GameActivity", "--es", "programId", "ets2"])

pid = None
t0 = time.time()
while time.time() - t0 < 30:
    r = subprocess.run(ADB + ["shell", "ps", "-A"], capture_output=True, text=True).stdout
    for ln in r.splitlines():
        if "runtime_worker" in ln:
            pid = ln.split()[1]
            break
    if pid: break
    time.sleep(0.3)
print("pid", pid, flush=True)
subprocess.run(ADB + ["forward", "tcp:5099", f"localabstract:fexgdb{pid}"])

s = None
while time.time() - t0 < 40:
    try:
        s = socket.create_connection(("localhost", 5099), timeout=1)
        s.settimeout(2)
        st = [b""]
        if send(s, st, "qSupported:swbreak+;hwbreak+;vContSupported+"):
            send(s, st, "QStartNoAckMode")
            break
        s = None
    except OSError:
        s = None
    time.sleep(0.15)
if not s:
    sys.exit("never connected")
print(f"[{time.time()-t0:.1f}s] connected", flush=True)

st = [b""]
# Intercept everything: empty pass list.
r = send(s, st, "QPassSignals:")
print("QPassSignals ->", r, flush=True)
send(s, st, "?")

# Continue; keep going through non-fatal stops until T07 (SIGBUS).
send(s, st, "c")
print("continued; waiting for stop...", flush=True)
s.settimeout(120)
stop = None
while time.time() - t0 < 120:
    pkt = read_packet(s, st)
    if not pkt:
        print("connection closed", flush=True)
        sys.exit(1)
    print("stop:", pkt[:80], flush=True)
    if pkt.startswith("T07") or pkt.startswith("T0b") or pkt.startswith("T0B"):
        stop = pkt
        break
    send(s, st, "c")
if not stop:
    sys.exit("no fatal stop")

# Parse stop reply Txx... and grab the thread.
r = send(s, st, "qfThreadInfo")
print("threads:", r, flush=True)
r = send(s, st, "g")
print("regs:", (r or "")[:400], flush=True)

# Find faulting thread RIP via qVexaThreads and dump its stack.
r = send(s, st, "qVexaThreads")
print("vexathreads:", r, flush=True)
fields = {}
if r:
    # First field order per FEX: tid,rip,rsp,...,rbp (as used in rsp_exec2)
    for fld in r.split(","):
        p = fld.split(":")
        if len(p) >= 3:
            tid, rip_s, rsp_s = p[0], p[1], p[2]
            try:
                rsp = int(rsp_s, 16)
            except ValueError:
                continue
            mem = rdmem(s, rsp - 0x400, 0x2000) or b""
            with open(sys.argv[1] if len(sys.argv) > 1 else "bus_dump.txt", "a") as out:
                out.write(f"stop={stop}\n")
                out.write(f"tid={tid} rip={rip_s} rsp={rsp_s}\n")
                for i in range(0, len(mem) - 8, 8):
                    q = int.from_bytes(mem[i:i + 8], "little")
                    if q > 0x10000:
                        out.write(f"  @{rsp - 0x400 + i:x} = {q:016x}\n")
print("done", flush=True)
