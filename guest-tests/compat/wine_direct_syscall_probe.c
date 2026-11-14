// Windows-native ABI regression probe. Build with the NDK clang COFF target; no CRT.

typedef unsigned long DWORD; typedef unsigned long long U64; typedef long NTSTATUS;
__declspec(dllimport) void* __stdcall GetModuleHandleA(const char*);
__declspec(dllimport) void* __stdcall GetProcAddress(void*,const char*);
__declspec(dllimport) void* __stdcall VirtualAlloc(void*,U64,DWORD,DWORD);
__declspec(dllimport) void* __stdcall CreateFileA(const char*,DWORD,DWORD,void*,DWORD,DWORD,void*);
__declspec(dllimport) int __stdcall WriteFile(void*,const void*,DWORD,DWORD*,void*);
__declspec(dllimport) int __stdcall CloseHandle(void*);
__declspec(dllimport) void __stdcall ExitProcess(DWORD);
__declspec(dllimport) int __stdcall IsDebuggerPresent(void);
__declspec(dllimport) int __stdcall CheckRemoteDebuggerPresent(void*,int*);
static void* file;
static void out(const char* s){DWORD n=0,w=0;while(s[n])++n;WriteFile(file,s,n,&w,0);}
static void hex(U64 n){char b[19];b[0]='0';b[1]='x';for(int i=0;i<16;i++)b[2+i]="0123456789abcdef"[(n>>(60-i*4))&15];b[18]=0;out(b);out("\r\n");}
typedef NTSTATUS (__stdcall *query)(void*,DWORD,void*,DWORD,DWORD*);
void probe_entry(void){
 file=CreateFileA("Z:\\data\\user\\0\\com.critical.vexaemulator\\files\\review-proton-20261114\\brawlhalla-debugger\\nt-probe.txt",0x40000000,3,0,2,0,0);
 out("IsDebuggerPresent=");hex(IsDebuggerPresent());int remote=99;int ok=CheckRemoteDebuggerPresent((void*)-1,&remote);out("CheckRemoteDebuggerPresent ok/value=");hex(ok);hex(remote);
 unsigned char* fn=(unsigned char*)GetProcAddress(GetModuleHandleA("ntdll.dll"),"NtQueryInformationProcess");out("NtQueryInformationProcess address=");hex((U64)fn);
 DWORD returned=0; U64 expectedPeb=0; int failed=0; unsigned char info[48];for(int i=0;i<48;i++)info[i]=0;NTSTATUS s=((query)fn)((void*)-1,0,info,48,0);out("normal status/PEB/BeingDebugged=");hex((DWORD)s);U64 peb=*(U64*)(info+8);expectedPeb=peb;hex(peb);if(!s&&peb)hex(*(unsigned char*)(peb+2));
 DWORD number=0xffffffff;for(int i=0;i<24;i++)if(fn[i]==0xb8){number=*(DWORD*)(fn+i+1);break;}out("syscall number=");hex(number);
 if(number<0x1000){unsigned char* stub=VirtualAlloc(0,4096,0x3000,0x40);unsigned char code[]={0x4c,0x8b,0xd1,0xb8,0,0,0,0,0x0f,0x05,0xc3};for(int i=0;i<11;i++)stub[i]=code[i];*(DWORD*)(stub+4)=number;for(int i=0;i<48;i++)info[i]=0;s=((query)stub)((void*)-1,0,info,48,&returned);out("direct status/PEB=");hex((DWORD)s);hex(*(U64*)(info+8));out("direct returned length=");hex(returned);
 failed=s!=0 || !expectedPeb || *(U64*)(info+8)!=expectedPeb || returned!=48;
 NTSTATUS normal=((query)fn)((void*)-1,0,info,0,&returned);
 NTSTATUS direct=((query)stub)((void*)-1,0,info,0,&returned);
 out("short buffer normal/direct status=");hex((DWORD)normal);hex((DWORD)direct);failed|=normal!=direct;
 normal=((query)fn)((void*)-1,0xffffffff,info,48,0);direct=((query)stub)((void*)-1,0xffffffff,info,48,0);
 out("invalid class normal/direct status=");hex((DWORD)normal);hex((DWORD)direct);failed|=normal!=direct;
 } else failed=1;
 // Exercise memory protection and modified code through the direct NT ABI.
 typedef NTSTATUS (__stdcall *protect)(void*,void**,U64*,DWORD,DWORD*);
 unsigned char* protectFn=GetProcAddress(GetModuleHandleA("ntdll.dll"),"NtProtectVirtualMemory");
 unsigned char* protectStub=VirtualAlloc(0,4096,0x3000,0x40);
 unsigned char protectCode[]={0x4c,0x8b,0xd1,0xb8,0,0,0,0,0x0f,0x05,0xc3};
 DWORD protectNumber=0xffffffff;
 for(int i=0;i<24;i++)if(protectFn[i]==0xb8){protectNumber=*(DWORD*)(protectFn+i+1);break;}
 for(int i=0;i<11;i++)protectStub[i]=protectCode[i];*(DWORD*)(protectStub+4)=protectNumber;
 unsigned char* codePage=VirtualAlloc(0,4096,0x3000,0x40);
 codePage[0]=0xb8;*(DWORD*)(codePage+1)=7;codePage[5]=0xc3;
 int before=((int(*)(void))codePage)();void* base=codePage;U64 size=4096;DWORD old=0;
 NTSTATUS protectStatus=((protect)protectStub)((void*)-1,&base,&size,0x40,&old);
 out("direct protect status/old protection=");hex((DWORD)protectStatus);hex(old);
 *(DWORD*)(codePage+1)=19;
 base=codePage;size=4096;protectStatus|=((protect)protectStub)((void*)-1,&base,&size,0x20,&old);
 int after=((int(*)(void))codePage)();out("modified code before/after=");hex(before);hex(after);
 failed|=protectStatus!=0 || before!=7 || after!=19;
 out(failed ? "FAIL\r\n" : "PASS\r\n");CloseHandle(file);ExitProcess(failed);
}
