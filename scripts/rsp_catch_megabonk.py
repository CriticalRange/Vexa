#!/usr/bin/env python3
import socket, sys, time, subprocess
ADB=["adb","-s","TSORX4OB45L779WO"]
def csum(d): return f"{sum(d.encode())%256:02x}"
def rpkt(s,st):
    while True:
        i=st[0].find(b"$")
        if i==-1:
            c=s.recv(65536)
            if not c: return None
            st[0]=c; continue
        j=st[0].find(b"#",i)
        if j!=-1 and len(st[0])>=j+3:
            r=st[0][i+1:j].decode(errors="replace"); st[0]=st[0][j+3:]; s.sendall(b"+"); return r
        c=s.recv(65536)
        if not c: return None
        st[0]+=c
def send(s,p):
    st=[b""]
    try: s.sendall(f"${p}#{csum(p)}".encode())
    except OSError: return None
    return rpkt(s,st)
def rm(s,a,n):
    r=send(s,f"m{a:x},{n:x}")
    if not r or r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except: return None
subprocess.run(ADB+["shell","am","force-stop","com.critical.vexaemulator"])
time.sleep(0.8)
subprocess.Popen(ADB+["shell","am","start","-n","com.critical.vexaemulator/.GameActivity","--es","programId","megabonk"])
t0=time.time(); sockpid=None
while time.time()-t0<25:
    r=subprocess.run(ADB+["shell","cat","/proc/net/unix"],capture_output=True,text=True).stdout
    for ln in r.splitlines():
        if "fexgdb" in ln:
            sockpid=ln.split("fexgdb")[-1].strip(); break
    if sockpid: break
    time.sleep(0.1)
print("fexgdb"+str(sockpid),f"{time.time()-t0:.1f}s",flush=True)
subprocess.run(ADB+["forward","tcp:5099",f"localabstract:fexgdb{sockpid}"])
s=None
while time.time()-t0<40:
    try:
        s=socket.create_connection(("localhost",5099),timeout=1); s.settimeout(3)
        if send(s,"qSupported") is not None:
            send(s,"QStartNoAckMode");break
        s=None
    except OSError: s=None; time.sleep(0.05)
if not s: sys.exit("no connect")
print("connected",flush=True)
plist=";".join(f"{i:x}" for i in range(1,65) if i!=0xb)
send(s,f"QPassSignals:{plist}")
s.settimeout(120);st=[b""]
names=["rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp","r8","r9","r10","r11","r12","r13","r14","r15","rip"]
segs=[]
while True:
    try: pkt=rpkt(s,st)
    except Exception as e: print("rf",e);break
    if pkt is None: print("closed");break
    if pkt.startswith("T0b"):
        print("T0b FULL:",pkt,flush=True)
        tid=None
        for kv in pkt[1:].split(";"):
            if kv.startswith("thread:"):tid=int(kv.split(":")[1],16)
        if tid: send(s,f"Hg{tid:x}")
        g=send(s,"g"); regs=bytes.fromhex(g) if g else b""
        R={n:int.from_bytes(regs[i*8:i*8+8],"little") for i,n in enumerate(names) if len(regs)>=i*8+8}
        qt=send(s,"qVexaThreads"); open("catch_threads_mb.txt","w").write(str(qt))
        segs.append((pkt,R))
        st_=rm(s,R.get("rsi",0)-0x100,0x800); open("catch_stack_mb.bin","wb").write(st_ or b""); open("catch_stack_base.txt","w").write(hex(R.get("rsi",0)-0x100)+" "+hex(R.get("rip",0)))
        open("catch_maps_mb.txt","w").write(subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat","/proc/"+str(sockpid)+"/maps"],capture_output=True,text=True).stdout)
        mem=rm(s,R.get("rip",0)-64,128); open("catch_code_mb.bin","wb").write(mem or b"")
        if len(segs)>=1: break
        send(s,"vCont;c");continue
    if pkt.startswith("T"): send(s,"vCont;c");continue
for pkt,R in segs:
    print("---",pkt[:80])
    print({k:hex(v) for k,v in R.items()})
s.close()
