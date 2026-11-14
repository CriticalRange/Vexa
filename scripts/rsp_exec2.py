#!/usr/bin/env python3
# Race: relaunch ets2, grab worker pid, forward, connect gdbserver,
# poll qVexaThreads; when any thread rip enters the suspected libc region
# (the 0xef000-0xf4000 file-off window containing the crash fn), pause all
# threads and dump that thread's stack + regs.
import socket, sys, time, subprocess, threading

ADB=["adb","-s","TSORX4OB45L779WO"]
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

subprocess.run(ADB+["shell","am","force-stop","com.critical.vexaemulator"])
time.sleep(0.8)
subprocess.run(ADB+["shell","am","start","-n","com.critical.vexaemulator/.GameActivity","--es","programId","ets2"])

pid = None
t0 = time.time()
while time.time()-t0 < 30:
    r = subprocess.run(ADB+["shell","ps","-A"], capture_output=True, text=True).stdout
    for ln in r.splitlines():
        if "runtime_worker" in ln:
            pid = ln.split()[1]; break
    if pid: break
    time.sleep(0.3)
print("pid", pid, flush=True)
subprocess.run(ADB+["forward","tcp:5099",f"localabstract:fexgdb{pid}"])

s=None
while time.time()-t0 < 40:
    try:
        s = socket.create_connection(("localhost",5099), timeout=1)
        s.settimeout(2); st=[b""]
        if send(s,st,"qSupported:swbreak+;hwbreak+;vContSupported+"):
            send(s,st,"QStartNoAckMode"); break
        s=None
    except OSError:
        s=None
    time.sleep(0.15)
if not s: sys.exit("never connected")
print(f"[{time.time()-t0:.1f}s] connected", flush=True)

# pull maps now (game still early)
maps = subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat",f"/proc/{pid}/maps"], capture_output=True, text=True).stdout
if "libc.so.6" not in maps:
    maps = subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat","files/artifacts/ets2/runtime_worker.maps"], capture_output=True, text=True).stdout
rxp=None; exe_rng=None
for line in maps.splitlines():
    if "libc.so.6" in line and "r-xp" in line: rxp=int(line.split("-")[0],16)
    if "eurotrucks2" in line and "r-xp" in line and exe_rng is None:
        a,b=line.split()[0].split("-"); exe_rng=(int(a,16),int(b,16))
lo = rxp + (0xf2440-0x28000); hi = rxp + (0xf2620-0x28000)
print(f"rxp={rxp:x} watch {lo:x}-{hi:x}", flush=True)

while True:
    r = send(s,[b""],"qVexaThreads")
    if r is None:
        print("server gone", flush=True); break
    for fld in r.split(","):
        p=fld.split(":")
        if len(p)>=3:
            try: rip=int(p[1],16)
            except ValueError: continue
            if lo<=rip<=hi:
                tid=p[0]; rsp=int(p[2],16); rbp=int(p[4],16) if len(p)>=5 else 0
                print(f"HIT tid={tid} rip={rip:x}", flush=True)
                send(s,[b""],"Z0,0,1")
                mem = rdmem(s, rsp-0x400, 0x3000) or b""
                with open(sys.argv[1],"w") as out:
                    out.write(f"tid={tid} rip={rip:x} rsp={rsp:x} rbp={rbp:x} rxp={rxp:x} exe={exe_rng[0]:x}-{exe_rng[1]:x}\n")
                    for i in range(0,len(mem)-8,8):
                        q=int.from_bytes(mem[i:i+8],"little")
                        tag="EXE" if exe_rng[0]<=q<exe_rng[1] else ("LIBC" if rxp<=q<rxp+0x200000 else "")
                        if tag: out.write(f"  @{rsp-0x400+i:x} = {q:016x} {tag}\n")
                    for i in range(0,len(mem),16):
                        c=mem[i:i+16]; a="".join(chr(b) if 32<=b<127 else "." for b in c)
                        out.write(f"  raw {rsp-0x400+i:x}: {c.hex()}  {a}\n")
                print("dumped", flush=True); sys.exit(0)
