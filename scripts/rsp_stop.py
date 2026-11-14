#!/usr/bin/env python3
# Relaunch ets2, connect to FEX gdbserver, QPassSignals everything EXCEPT
# SIGSEGV (0xb) so the faulting thread halts live; then dump regs + stack.
import socket, sys, time, subprocess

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

pid=None; t0=time.time()
while time.time()-t0 < 30:
    r = subprocess.run(ADB+["shell","ps","-A"], capture_output=True, text=True).stdout
    for ln in r.splitlines():
        if "runtime_worker" in ln: pid=ln.split()[1]; break
    if pid: break
    time.sleep(0.25)
print("pid", pid, flush=True)
subprocess.run(ADB+["forward","tcp:5099",f"localabstract:fexgdb{pid}"])

s=None
while time.time()-t0 < 40:
    try:
        s = socket.create_connection(("localhost",5099), timeout=1)
        s.settimeout(3); st=[b""]
        if send(s,st,"qSupported:swbreak+;hwbreak+;vContSupported+"):
            send(s,st,"QStartNoAckMode"); break
        s=None
    except OSError:
        s=None
    time.sleep(0.15)
if not s: sys.exit("never connected")
print(f"[{time.time()-t0:.1f}s] connected", flush=True)

# pass all signals except SIGSEGV(11=b) and SIGBUS(7 needed for splitlocks? pass it anyway)
send(s,[b""],"QPassSignals:0;1;2;3;4;5;6;7;8;9;a;c;d;e;f;10;11;12;13;14;15;16;17;18;19;1a;1b;1c;1d;1e;1f;20;21;22;23;24;25;26;27;28;29;2a;2b;2c;2d;2e;2f;30;31;32;33;34;35;36;37;38;39;3a;3b;3c;3d;3e;3f;40")
# oops that passes everything including b. Correct: build list excluding 0xb and 0x7? keep 7.
plist=";".join(f"{i:x}" for i in range(0,65) if i not in (0xb,))
send(s,[b""],f"QPassSignals:{plist}")

s.settimeout(60)
st=[b""]
while True:
    try:
        pkt = read_packet(s, st)
    except (socket.timeout, OSError) as e:
        print("read fail", e, flush=True); break
    if pkt is None:
        print("closed", flush=True); break
    print("STOP", pkt, flush=True)
    if pkt.startswith("T0b") or pkt.startswith("T05") or pkt.startswith("T"):
        tid = None
        for kv in pkt[1:].split(";"):
            if kv.startswith("thread:"):
                tid = int(kv.split(":")[1],16)
        # select thread
        send(s,[b""],f"HGtid" if tid is None else f"Hg{tid:x}")
        g = send(s,[b""],"g")
        print("regs:", g, flush=True)
        regs=[]
        if g:
            regs=[int.from_bytes(bytes.fromhex(g[i:i+16].ljust(16,'0')),"little") for i in range(0,len(g),16)][:18]
            print("rip=%x rsp=%x rbp=%x" % (regs[16], regs[7], regs[6]), flush=True)
        rsp = regs[7] if regs else 0
        out=open(sys.argv[1],"w")
        out.write("regs:"+str(g)+"\n")
        # libc rxp from maps artifact
        maps = subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat",f"/proc/{pid}/maps"],capture_output=True,text=True).stdout
        rxp=exe=None
        for line in maps.splitlines():
            if "libc.so.6" in line and "r-xp" in line: rxp=int(line.split("-")[0],16)
            if "eurotrucks2" in line and "r-xp" in line and exe is None:
                exe=int(line.split("-")[0],16)
        out.write(f"rxp={rxp:x} exe={exe:x}\n")
        if rsp:
            mem = rdmem(s, rsp-0x400, 0x4000) or b""
            for i in range(0,len(mem),16):
                c=mem[i:i+16]
                q8=int.from_bytes(mem[i:i+8],"little") if i+8<=len(mem) else 0
                tag=""
                if rxp and rxp<=q8<rxp+0x200000: tag="LIBC "+hex(q8-rxp+0x28000)
                if exe and exe<=q8<exe+0x4000000: tag="EXE "+hex(q8)
                a="".join(chr(b) if 32<=b<127 else "." for b in c)
                out.write(f"{rsp-0x400+i:x}: {c.hex()}  {a} {tag}\n")
        # also rbp chain
        if regs:
            rbp=regs[6]
            for d in range(16):
                m=rdmem(s,rbp,16)
                if not m or len(m)<16: break
                n=int.from_bytes(m[:8],"little"); rr=int.from_bytes(m[8:],"little")
                out.write(f"frame[{d}] rbp={rbp:x} ret={rr:x}\n")
                if n<=rbp or n==0 or rr==0: break
                rbp=n
        out.close(); print("dumped", flush=True)
        # stay: maybe more stops
