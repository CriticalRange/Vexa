#!/usr/bin/env python3
# Relaunch ets2, attach to fexgdb<worker_pid> ASAP, pass all but SIGSEGV,
# on stop: dump regs, stack, find link_map + reloc_index -> symbol name.
import socket, sys, time, subprocess, struct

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
def send(s, p):
    st=[b""]
    try: s.sendall(f"${p}#{csum(p)}".encode())
    except OSError: return None
    return read_packet(s, st)
def rdmem(s, addr, n):
    r = send(s, f"m{addr:x},{n:x}")
    if not r or r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except ValueError: return None
def q(d,o): return int.from_bytes(d[o:o+8],"little") if o+8<=len(d) else 0

subprocess.run(ADB+["shell","am","force-stop","com.critical.vexaemulator"])
time.sleep(0.8)
subprocess.run(ADB+["shell","am","start","-n","com.critical.vexaemulator/.GameActivity","--es","programId","ets2"])
pid=None; t0=time.time()
while time.time()-t0<30:
    r=subprocess.run(ADB+["shell","ps","-A"],capture_output=True,text=True).stdout
    for ln in r.splitlines():
        if "runtime_worker" in ln: pid=ln.split()[1];break
    if pid:break
    time.sleep(0.2)
print("pid",pid,flush=True)
subprocess.run(ADB+["forward","tcp:5099",f"localabstract:fexgdb{pid}"])
s=None
while time.time()-t0<40:
    try:
        s=socket.create_connection(("localhost",5099),timeout=1); s.settimeout(3)
        if send(s,"qSupported"): send(s,"QStartNoAckMode");break
        s=None
    except OSError: s=None
    time.sleep(0.1)
if not s: sys.exit("no connect")
print("connected",flush=True)
plist=";".join(f"{i:x}" for i in range(1,65) if i!=0xb)
send(s,f"QPassSignals:{plist}")
send(s,"vCont;c")
s.settimeout(60); st=[b""]
while True:
    try: pkt=read_packet(s,st)
    except Exception as e: print("rf",e);break
    if pkt is None: print("closed");break
    if pkt.startswith("T"):
        print("STOP",pkt[:80],flush=True)
        if "name:11" in pkt or pkt.startswith("T0b") or True:
            break
# regs of stopped thread
tid=None
for kv in pkt[1:].split(";"):
    if kv.startswith("thread:"): tid=int(kv.split(":")[1],16)
if tid: send(s,f"Hg{tid:x}")
g=send(s,"g")
regs=bytes.fromhex(g) if g else b""
names=["rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp","r8","r9","r10","r11","r12","r13","r14","r15","rip"]
R={n:int.from_bytes(regs[i*8:i*8+8],"little") for i,n in enumerate(names) if len(regs)>=i*8+8}
for k,v in R.items(): print(f"{k}={v:#x}")
maps=subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat",f"/proc/{pid}/maps"],capture_output=True,text=True).stdout
def mod(a):
    best=None
    for ln in maps.splitlines():
        p=ln.split()
        try: lo,hi=p[0].split("-")
        except: continue
        if int(lo,16)<=a<int(hi,16): return (p[-1] if len(p)>5 else "?",int(lo,16))
    return ("?",0)
print("rip:",mod(R["rip"]))
rsp=R["rsp"]
stk=rdmem(s,rsp,0x400) or b""
for i in range(0,min(len(stk),0x200),8):
    v=int.from_bytes(stk[i:i+8],"little")
    m,base=mod(v)
    if m!="?": print(f"stk+{i:#x}={v:#x} {m}+{v-base:#x}")
# PLT resolver: [rsp]=ret,[rsp+8]=lm,[rsp+16]=reloc_idx -> sym via lm
lm=q(stk,8); ridx=q(stk,16)
print("lm",hex(lm),"ridx",hex(ridx))
if lm>0x10000:
    lmbuf=rdmem(s,lm,0x100) or b""
    l_addr=q(lmbuf,0); l_name=q(lmbuf,8); l_ld=q(lmbuf,0x10)
    nm=rdmem(s,l_name,128) or b""
    print("obj:",nm.split(b'\0')[0].decode(errors='replace'),"l_addr",hex(l_addr))
    dyn=rdmem(s,l_ld,0x400) if l_ld else None
    if dyn:
        DT={}
        for i in range(0,len(dyn)-15,16):
            t,v=struct.unpack_from('<qQ',dyn,i)
            DT[t]=v
            if t==0: break
        jmprel=DT.get(23); relasz=DT.get(25); strtab=DT.get(5); symtab=DT.get(6); syment=DT.get(11,24)
        print("jmprel",hex(jmprel or 0),"sz",relasz,"strtab",hex(strtab or 0),"symtab",hex(symtab or 0))
        if jmprel and relasz and ridx*24<relasz:
            rela=rdmem(s,jmprel+ridx*24,24)
            if rela:
                r_off,r_info,r_add=struct.unpack_from('<QQq',rela)
                sym_i=r_info>>32; rtype=r_info&0xffffffff
                print(f"reloc off={r_off:#x} sym={sym_i} type={rtype}")
                if symtab and sym_i:
                    sym=rdmem(s,symtab+sym_i*24,24)
                    if sym:
                        st_name=struct.unpack_from('<I',sym,0)[0]
                        nm2=rdmem(s,strtab+st_name,64) if strtab else None
                        if nm2: print("SYMBOL:",nm2.split(b'\0')[0].decode(errors='replace'))
s.close()
