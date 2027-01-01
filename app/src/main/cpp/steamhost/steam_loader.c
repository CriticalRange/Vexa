// Starts Valve's ARM64 Steam client inside the app.
//
// Android lets an app run programs only from its own package, never from its data folder, but it
// does let it map code from there. So this program, which is in the package, maps the client's
// glibc loader ($VEXA_STEAM_GLIBC) and continues in it, as the kernel would have started it.
//
// Android also kills an app that uses certain system calls with SIGSYS, and glibc uses some before
// any other code can run. The handler installed here outlives the jump and answers them.
// No libc: nothing may depend on thread storage, which belongs to glibc later on.
typedef unsigned long u64; typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8;
enum { NR_ioctl = 29, NR_openat = 56, NR_close = 57, NR_pread64 = 67, NR_write = 64, NR_exit_group = 94,
       NR_rt_sigaction = 134, NR_rt_sigprocmask = 135, NR_munmap = 215, NR_mmap = 222 };
enum { SIGSYS = 31, ENOSYS = 38, EPERM = 1 };
enum { AT_NULL = 0, AT_PHDR = 3, AT_PHENT = 4, AT_PHNUM = 5, AT_PAGESZ = 6, AT_BASE = 7, AT_ENTRY = 9 };

static long sys(long n, long a, long b, long c, long d, long e, long f) {
  register long x8 __asm__("x8") = n; register long x0 __asm__("x0") = a; register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c; register long x3 __asm__("x3") = d; register long x4 __asm__("x4") = e;
  register long x5 __asm__("x5") = f;
  __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
  return x0;
}
static u64 length(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static void fail(const char *why) {
  sys(NR_write, 2, (long)"[steam loader] ", 15, 0, 0, 0); sys(NR_write, 2, (long)why, length(why), 0, 0, 0);
  sys(NR_write, 2, (long)"\n", 1, 0, 0, 0); sys(NR_exit_group, 126, 0, 0, 0, 0, 0); __builtin_unreachable();
}
void *memset(void *p, int v, u64 n) { u8 *b = p; while (n--) *b++ = v; return p; }

// Steam's own locks between processes ask for the list glibc has registered. Glibc keeps it at the same
// place in every thread's block, so one registration tells where. Android's kernel never learns of it:
// a lock whose owner dies stays taken, which VEXA covers by starting every session with empty shared memory.
static long robust_offset;
static long thread_block(void) { long t; __asm__("mrs %0, tpidr_el0" : "=r"(t)); return t; }

// The kernel's ucontext: registers x0..x30 start at 184.
static void blocked_call(int sig, const u8 *info, u8 *context) {
  (void)sig; long *x = (long *)(context + 184); long result;
  switch (*(const int *)(info + 24)) {
  case 99: robust_offset = x[0] - thread_block(); result = 0; break;                // set_robust_list
  case 100:                                                                         // get_robust_list
    if (!robust_offset || (x[0] && x[0] != sys(178, 0, 0, 0, 0, 0, 0))) { result = -EPERM; break; }
    *(long *)x[1] = thread_block() + robust_offset; *(long *)x[2] = 24; result = 0; break;
  case 202: result = sys(242, x[0], x[1], x[2], 0, 0, 0); break;                    // accept -> accept4
  case 143 ... 149: case 151: case 152: case 159: result = -EPERM; break;           // changing user or group
  default: result = -ENOSYS;
  }
  x[0] = result;
}
struct action { void (*handler)(int, const u8 *, u8 *); u64 flags; void (*restorer)(void); u64 mask; };

struct elf { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct segment { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; };

__attribute__((used, visibility("hidden"))) u64 prepare(long *stack) {
  char **env = (char **)(stack + 1 + stack[0] + 1); const char *path = 0, name[] = "VEXA_STEAM_GLIBC=";
  for (; *env; env++) { u64 i = 0; while (name[i] && (*env)[i] == name[i]) i++; if (!name[i]) path = *env + i; }
  u64 (*aux)[2] = (u64 (*)[2])(env + 1); u64 page = 4096; for (int i = 0; aux[i][0]; i++) if (aux[i][0] == AT_PAGESZ) page = aux[i][1];
  if (!path) fail("VEXA_STEAM_GLIBC is not set");

  // Filled in at run time: nobody relocates this program, so it may hold no addresses.
  volatile struct action act; act.handler = blocked_call; act.flags = 4 /* SA_SIGINFO */ | 0x40000000 /* SA_NODEFER */ | 0x10000000 /* SA_RESTART */; act.restorer = 0; act.mask = 0;
  u64 unblock = 1ul << (SIGSYS - 1);
  if (sys(NR_rt_sigaction, SIGSYS, (long)&act, 0, 8, 0, 0)) fail("no SIGSYS handler");
  sys(NR_rt_sigprocmask, 1, (long)&unblock, 0, 8, 0, 0);

  long fd = sys(NR_openat, -100, (long)path, 02000000, 0, 0, 0); if (fd < 0) fail("cannot open the client's loader");
  struct elf h; struct segment s[16];
  if (sys(NR_pread64, fd, (long)&h, sizeof h, 0, 0, 0) != sizeof h || *(u32 *)h.ident != 0x464c457f || h.type != 3 || h.machine != 183 ||
      h.phentsize != sizeof *s || h.phnum > 16 || sys(NR_pread64, fd, (long)s, h.phnum * sizeof *s, h.phoff, 0, 0) != (long)(h.phnum * sizeof *s))
    fail("the client's loader is not valid");
  u64 end = 0, align = 65536; for (int i = 0; i < h.phnum; i++) if (s[i].type == 1 && s[i].vaddr + s[i].memsz > end) end = s[i].vaddr + s[i].memsz;
  end = (end + page - 1) & -page; if (!end) fail("the client's loader is empty");
  u64 area = sys(NR_mmap, 0, end + align, 0, 0x4022, -1, 0); if (area > -4096ul) fail("no address space"); // PRIVATE | ANONYMOUS | NORESERVE
  u64 base = (area + align - 1) & -align;
  if (base > area) sys(NR_munmap, area, base - area, 0, 0, 0, 0);
  sys(NR_munmap, base + end, area + end + align - (base + end), 0, 0, 0, 0);
  for (int i = 0; i < h.phnum; i++) {
    if (s[i].type != 1) continue;
    u64 from = s[i].vaddr & -page, lead = s[i].vaddr - from, file = lead + s[i].filesz, all = (lead + s[i].memsz + page - 1) & -page;
    u64 mapped = (file + page - 1) & -page; int prot = (s[i].flags & 4 ? 1 : 0) | (s[i].flags & 2 ? 2 : 0) | (s[i].flags & 1 ? 4 : 0);
    if (mapped && (u64)sys(NR_mmap, base + from, mapped, prot, 0x12, fd, s[i].offset - lead) != base + from) fail("cannot map the client's loader");
    if (all > mapped && (u64)sys(NR_mmap, base + from + mapped, all - mapped, prot, 0x32, -1, 0) != base + from + mapped) fail("cannot map the client's loader");
    if (s[i].memsz > s[i].filesz && mapped > file) memset((void *)(base + from + file), 0, mapped - file);
  }
  sys(NR_close, fd, 0, 0, 0, 0, 0);
  // glibc's loader was "started directly" when the auxiliary vector describes the loader itself.
  for (int i = 0; aux[i][0]; i++) switch (aux[i][0]) {
    case AT_PHDR: aux[i][1] = base + h.phoff; break; case AT_PHENT: aux[i][1] = h.phentsize; break;
    case AT_PHNUM: aux[i][1] = h.phnum; break; case AT_BASE: aux[i][1] = 0; break; case AT_ENTRY: aux[i][1] = base + h.entry; break;
  }
  return base + h.entry;
}
__asm__(".globl _start\n.type _start,%function\n_start:\n  bti c\n  mov x29, #0\n  mov x30, #0\n  mov x0, sp\n  bl prepare\n  mov x16, x0\n  mov x0, #0\n  mov x1, #0\n  mov x2, #0\n  mov x3, #0\n  mov x30, #0\n  br x16\n");
