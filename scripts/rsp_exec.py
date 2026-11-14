#!/usr/bin/env python3
# Poll qVexaThreads; when the suspected crashing thread's RIP lands inside
# the guest libc exec/spawn region (file off 0xe0000..0x100000), pause all
# threads via a Z packet, then dump registers + stack of that thread.
import socket, sys, time, subprocess, re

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
    r = send(s, [b""], f"m{addr:x},{n:x}")
    if not r or r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except ValueError: return None

# pull maps to compute libc r-xp base
maps = subprocess.run(["adb","-s","TSORX4OB45L779WO","shell",
    "run-as com.critical.vexaemulator cat files/artifacts/ets2/runtime_worker.maps"],
    capture_output=True, text=True).stdout
rxp = None
exe_rng = None
for line in maps.splitlines():
    if "libc.so.6" in line and "r-xp" in line:
        rxp = int(line.split("-")[0], 16)
    if "eurotrucks2" in line and "r-xp" in line and exe_rng is None:
        a, b = line.split()[0].split("-")
        exe_rng = (int(a,16), int(b,16))
if rxp is None:
    sys.exit("no libc map")
# libc file off of exec region ~0xef860..0xf2600; r-xp covers file off 0x28000
exec_lo = rxp + (0xe0000 - 0x28000)
exec_hi = rxp + (0x100000 - 0x28000)
print(f"libc r-xp {rxp:x} exec window {exec_lo:x}-{exec_hi:x} exe {exe_rng}", flush=True)

s = None
t0 = time.time()
while time.time() - t0 < 90:
    try:
        s = socket.create_connection(("localhost", 5099), timeout=2)
        s.settimeout(3)
        st = [b""]
        if send(s, st, "qSupported:swbreak+;hwbreak+;vContSupported+"):
            send(s, st, "QStartNoAckMode")
            break
    except OSError:
        s = None
    time.sleep(0.2)
else:
    sys.exit("never connected")
print(f"[{time.time()-t0:.1f}s] connected", flush=True)

deadline = time.time() + 120
while time.time() < deadline:
    r = send(s, [b""], "qVexaThreads")
    if r is None:
        print("server gone", flush=True)
        break
    for fld in r.split(","):
        parts = fld.split(":")
        if len(parts) >= 3:
            try: rip = int(parts[1], 16)
            except ValueError: continue
            if exec_lo <= rip <= exec_hi:
                tid = parts[0]
                rsp = int(parts[2], 16)
                rbp = int(parts[4], 16) if len(parts) >= 5 else 0
                print(f"HIT tid={tid} rip={rip:x} rsp={rsp:x} rbp={rbp:x}", flush=True)
                send(s, [b""], "Z0,0,1")          # pause all threads
                mem = rdmem(s, rsp - 0x200, 0x2000) or b""
                out = open(sys.argv[1], "w")
                out.write(f"tid={tid} rip={rip:x} rsp={rsp:x} rbp={rbp:x}\n")
                out.write(f"exe_range={exe_rng[0]:x}-{exe_rng[1]:x} libc_rxp={rxp:x}\n")
                # scan: code pointers into exe/libc + ascii strings
                for i in range(0, len(mem) - 8, 8):
                    q = int.from_bytes(mem[i:i+8], "little")
                    tag = ""
                    if exe_rng[0] <= q < exe_rng[1]: tag = "EXE"
                    elif rxp <= q < rxp + 0x200000: tag = "LIBC"
                    if tag or 0x400000 < q < 0x800000000000:
                        out.write(f"  stack+{i-0x200:06x} @ {rsp-0x200+i:x} = {q:016x} {tag}\n")
                # dump raw bytes around rsp for string recovery
                for i in range(0, len(mem), 16):
                    chunk = mem[i:i+16]
                    asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
                    out.write(f"  raw {rsp-0x200+i:x}: {chunk.hex()}  {asc}\n")
                out.close()
                print("dumped", flush=True)
                sys.exit(0)
    time.sleep(0.05)
print("done", flush=True)
