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
subprocess.Popen(ADB+["shell","am","start","-n","com.critical.vexaemulator/.GameActivity","--es","programId","ets2"])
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
while True:
    try: pkt=rpkt(s,st)
    except Exception as e: print("rf",e);break
    if pkt is None: print("closed");break
    if pkt.startswith("T0b"): print("SIGSEGV",pkt[:60],flush=True);break
    if pkt.startswith("T"): send(s,"vCont;c");continue
maps=subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat",f"/proc/{sockpid}/maps"],capture_output=True,text=True).stdout
ldbase=None
for ln in maps.splitlines():
    if "ld-linux" in ln:
        ldbase=int(ln.split("-")[0],16);break
print("ld base",hex(ldbase))
for slot in (0x37a08,0x37a10,0x37a18,0x37a20):
    m=rm(s,ldbase+slot,8)
    print(f"slot {slot:#x}:",m.hex() if m else "?", int.from_bytes(m,"little") if m else "")
# also read flag global at 0x392a4 (errno-ish from 0x24de0 rip+0x144ba -> 0x24de6+6+0x144ba... compute: 0x24de6 is mov addr? insn at 0x24de0 len6 -> next 0x24de6? actually mov ebx,[rip+X]: next-rip=0x24de6+? len=6 -> next=0x24de6? we computed tgt=0x24de6+0x144ba? earlier: rip+0x144ba at insn 0x24de0 len7? use 0x24de7+0x144ba=0x392a1; ambiguous - read range
for va in (0x392a0,0x392a4,0x392a8):
    m=rm(s,ldbase+va,4)
    print(f"glob {va:#x}:", int.from_bytes(m,"little") if m else "?")
# instructions at fault
g=send(s,"g"); regs=bytes.fromhex(g) if g else b""
names=["rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp","r8","r9","r10","r11","r12","r13","r14","r15","rip"]
R={n:int.from_bytes(regs[i*8:i*8+8],"little") for i,n in enumerate(names) if len(regs)>=i*8+8}
print({k:hex(v) for k,v in R.items()})
m=rm(s,R["rip"],32)
if m:
    from capstone import Cs,CS_ARCH_X86,CS_MODE_64
    for i in Cs(CS_ARCH_X86,CS_MODE_64).disasm(m,R["rip"]): print(f"{i.address:x}: {i.mnemonic} {i.op_str}")
s.close()
