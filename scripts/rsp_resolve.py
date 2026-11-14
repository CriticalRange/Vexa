#!/usr/bin/env python3
# Catch SIGSEGV live on FEX gdbserver, dump guest regs+stack, then walk
# link_map/reloc to find which symbol lazy-resolved to NULL.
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
    s.sendall(f"${p}#{csum(p)}".encode())
    return read_packet(s, st)
def rdmem(s, addr, n):
    r = send(s, f"m{addr:x},{n:x}")
    if not r or r.startswith("E"): return None
    try: return bytes.fromhex(r)
    except ValueError: return None
def q(d, o): return int.from_bytes(d[o:o+8],"little") if o+8<=len(d) else 0

if len(sys.argv)<2:
    print("usage: rsp_resolve.py <pid>"); sys.exit(1)
pid=sys.argv[1]
subprocess.run(ADB+["forward","tcp:5099",f"localabstract:fexgdb{pid}"])
s=socket.create_connection(("localhost",5099), timeout=10); s.settimeout(10)
send(s,"qSupported:swbreak+;hwbreak+;vContSupported+")
send(s,"QStartNoAckMode")
plist=";".join(f"{i:x}" for i in range(0,65) if i!=0xb)
send(s,f"QPassSignals:{plist}")
send(s,"c")  # continue
st=[b""]
print("waiting for stop...", flush=True)
pkt=None
while True:
    try: pkt = read_packet(s, st)
    except Exception as e: print("readfail",e); break
    if pkt is None: print("closed"); break
    if pkt.startswith("T") and len(pkt)>3:
        print("STOP",pkt[:60],flush=True); break
if not pkt or not pkt.startswith("T"): sys.exit(1)
tid=None
for kv in pkt[1:].split(";"):
    if kv.startswith("thread:"): tid=int(kv.split(":")[1],16)
if tid: send(s,f"Hg{tid:x}")
g=send(s,"g")
regs=bytes.fromhex(g) if g else b""
vals=[int.from_bytes(regs[i:i+8],"little") for i in range(0,min(len(regs),8*17),8)]
names=["rax","rbx","rcx","rdx","rsi","rdi","rbp","rsp","r8","r9","r10","r11","r12","r13","r14","r15","rip"]
R=dict(zip(names,vals))
for k in names: print(f"{k}={R.get(k,0):#x}")
rip=R["rip"]; rsp=R["rsp"]
out=open(sys.argv[2] if len(sys.argv)>2 else "C:/Users/zeytu/Documents/vexa/rsp_resolve_out.txt","w")
out.write(f"rip={rip:#x} rsp={rsp:#x} rbp={R['rbp']:#x}\n")

# fetch maps
maps=subprocess.run(ADB+["shell","run-as","com.critical.vexaemulator","cat",f"/proc/{pid}/maps"],
                    capture_output=True,text=True).stdout
def mod(a):
    for ln in maps.splitlines():
        try: lo,hi=ln.split()[0].split("-")
        except: continue
        if int(lo,16)<=a<int(hi,16): return ln.split()[-1] if len(ln.split())>5 else "?", int(lo,16)
    return "?",0
print("rip mod:",mod(rip))

# dump stack
stk=rdmem(s,rsp,0x800) or b""
out.write("== stack ==\n")
for i in range(0,len(stk),8):
    v=q(stk,i)
    m,base=mod(v)
    tag=""
    if m not in ("?","[anon:FEXMem_Misc]") : tag=f" -> {m}+{v-base:#x}"
    out.write(f"{rsp+i:#x}: {v:#x}{tag}\n")

# try PLT resolver layout: [rsp]=ret [rsp+8]=link_map [rsp+16]=reloc_idx
# scan stack for link_map-like ptr: points to mapped mem whose first qword is l_addr
seen=set()
for i in range(0,len(stk),8):
    v=q(stk,i)
    if v<0x10000 or v in seen: continue
    m,base=mod(v)
    if m=="?" or "stack" in m or "heap" in m or v in (rsp,): continue
    lm=rdmem(s,v,0x200)
    if not lm or len(lm)<0x100: continue
    l_addr=q(lm,0); l_name=q(lm,8); l_ld=q(lm,0x10)
    if l_name:
        nm=rdmem(s,l_name,128)
        if nm and all(32<=b<127 or b==0 for b in nm):
            soname=nm.split(b"\0")[0].decode(errors="replace")
            if soname and (".so" in soname or "trucks" in soname or "/" in soname):
                print(f"link_map@{v:#x} l_addr={l_addr:#x} name={soname} l_ld={l_ld:#x}",flush=True)
                out.write(f"link_map@{v:#x} l_addr={l_addr:#x} name={soname}\n")
                seen.add(v)
out.close()
print("done")
