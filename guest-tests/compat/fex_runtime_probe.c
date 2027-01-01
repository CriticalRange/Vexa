/* Freestanding x86-64 guest probe for the Android runtime: private /tmp and
 * /dev/shm, descriptor protection, code invalidation on mprotect, and the cost
 * of syscalls, mprotect and block lookups. Run by run_device_probe.py.
 *   probe check            correctness, exit 0 when everything passes
 *   probe sweep            every syscall number, none may be fatal
 *   probe bench            timings, one "name value unit" per line
 */
typedef unsigned long u64;
typedef long i64;
typedef unsigned char u8;

static i64 sc(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
  register i64 r10 __asm__("r10") = d;
  register i64 r8 __asm__("r8") = e;
  register i64 r9 __asm__("r9") = f;
  i64 r;
  __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
  return r;
}
#define S0(n) sc(n, 0, 0, 0, 0, 0, 0)
#define S1(n, a) sc(n, (i64)(a), 0, 0, 0, 0, 0)
#define S2(n, a, b) sc(n, (i64)(a), (i64)(b), 0, 0, 0, 0)
#define S3(n, a, b, c) sc(n, (i64)(a), (i64)(b), (i64)(c), 0, 0, 0)
#define S4(n, a, b, c, d) sc(n, (i64)(a), (i64)(b), (i64)(c), (i64)(d), 0, 0)
enum { READ, WRITE, OPEN, CLOSE, MPROTECT = 10, DUP2 = 33, GETPID = 39, FORK = 57, EXIT = 60, WAIT4 = 61, TRUNCATE = 76, RENAME = 82, MKDIR,
       RMDIR, CREAT, LINK, UNLINK, SYMLINK, CHMOD = 90, GETPPID = 110, RENAMEAT = 264, UNLINKAT = 263, DUP3 = 292, RENAMEAT2 = 316 };
enum { R = 1, W = 2, X = 4 };
#define PAGE 4096
#define RDWR_CREAT_EXCL (2 | 0100 | 0200)

void* memset(void* d, int v, u64 n) { u8* p = d; while (n--) *p++ = v; return d; }
static u64 len(const char* s) { u64 n = 0; while (s[n]) ++n; return n; }
static void out(const char* s) { S3(WRITE, 1, s, len(s)); }
static void num(i64 v) {
  char b[24]; int i = 24; u64 u = v < 0 ? -v : v;
  do { b[--i] = '0' + u % 10; u /= 10; } while (u);
  if (v < 0) b[--i] = '-';
  S3(WRITE, 1, b + i, 24 - i);
}
static int failures;
static void expect(const char* what, i64 got, i64 want) {
  if (got == want) return;
  ++failures; out("FAIL "); out(what); out(": got "); num(got); out(", want "); num(want); out("\n");
}
static void* map(u64 size, int prot) { return (void*)sc(9, 0, size, prot, 0x22, -1, 0); }
static u64 now(void) { u64 t[2]; S2(228, 1, t); return t[0] * 1000000000ul + t[1]; }

/* mov eax, imm32; ret */
static void emit(u8* p, unsigned v) { p[0] = 0xb8; *(unsigned*)(p + 1) = v; p[5] = 0xc3; }
static int call(void* p) { return ((int (*)(void))p)(); }

static void check_paths(const char* dir) {
  char a[64], b[64], d[64]; u64 n = len(dir);
  for (u64 i = 0; i <= n; ++i) a[i] = b[i] = d[i] = dir[i];
  a[n] = b[n] = d[n] = '/'; a[n + 1] = 'a'; b[n + 1] = 'b'; d[n + 1] = 'd'; a[n + 2] = b[n + 2] = d[n + 2] = 0;
  S1(UNLINK, a); S1(UNLINK, b); S1(RMDIR, d);
  i64 fd = S3(OPEN, a, RDWR_CREAT_EXCL, 0600);
  expect("create", fd >= 0, 1);
  if (fd < 0) { out("  in "); out(dir); out(" errno "); num(-fd); out("\n"); return; }
  expect("write", S3(WRITE, fd, "hello", 5), 5); S1(CLOSE, fd);
  expect("truncate", S2(TRUNCATE, a, 3), 0);
  expect("chmod", S2(CHMOD, a, 0640), 0);
  expect("rename", S2(RENAME, a, b), 0);
  char buf[8]; fd = S3(OPEN, b, 0, 0);
  expect("reopen", fd >= 0, 1); expect("size after truncate", S3(READ, fd, buf, 8), 3); S1(CLOSE, fd);
  expect("renameat", S4(RENAMEAT, -100, b, -100, a), 0);
  expect("renameat2", sc(RENAMEAT2, -100, (i64)a, -100, (i64)b, 0, 0), 0);
  expect("symlink", S2(SYMLINK, "b", a), 0);
  fd = S3(OPEN, a, 0, 0); expect("open symlink", fd >= 0, 1); S1(CLOSE, fd);
  expect("unlink symlink", S1(UNLINK, a), 0);
  expect("unlinkat", S3(UNLINKAT, -100, b, 0), 0);
  expect("open removed", S3(OPEN, b, 0, 0), -2);
  fd = S2(CREAT, a, 0600); expect("creat", fd >= 0, 1); S1(CLOSE, fd); expect("unlink", S1(UNLINK, a), 0);
  expect("mkdir", S2(MKDIR, d, 0700), 0); expect("rmdir", S1(RMDIR, d), 0);
}

static i64 open_rootfs(void) { i64 fd = S3(OPEN, "/probe-rootfs-only", 0, 0); if (fd >= 0) S1(CLOSE, fd); return fd >= 0; }
static void check_descriptors(void) {
  expect("rootfs open", open_rootfs(), 1);
  /* What shells do: redirect any low number, unconditionally. */
  for (int fd = 3; fd < 300; ++fd) expect("dup2 low", S2(DUP2, 1, fd), fd);
  expect("rootfs open after low dup2", open_rootfs(), 1);
  int busy = 0;
  for (int fd = 300; fd < 2100; ++fd) {
    i64 r = S2(DUP2, 1, fd);
    if (r == -16) { ++busy; expect("dup3 busy", S3(DUP3, 1, fd, 0), -16); expect("dup2 bad source", S2(DUP2, 9999, fd), -9); }
    else expect("dup2 high", r, fd);
  }
  expect("FEX descriptors were found", busy > 0, 1);
  expect("rootfs open after dup2 sweep", open_rootfs(), 1);
  for (int fd = 3; fd < 2100; ++fd) S1(CLOSE, fd);
  expect("rootfs open after close sweep", open_rootfs(), 1);
}

static u8* fault_page; static volatile int faults;
static void on_segv(int s) { (void)s; ++faults; S3(MPROTECT, fault_page, PAGE, R | X); }
__attribute__((naked)) static void restorer(void) { __asm__("mov $15, %eax\nsyscall"); }
static void check_mprotect(void) {
  u8* p = map(3 * PAGE, R | W);
  emit(p, 1); expect("RW->RX", S3(MPROTECT, p, PAGE, R | X), 0); expect("run", call(p), 1);
  for (int i = 0; i < 200; ++i) {
    S3(MPROTECT, p, PAGE, R | X);               /* no-op change keeps the code */
    expect("RX->RX", call(p), i + 1);
    S3(MPROTECT, p, PAGE, R | W); emit(p, i + 2); S3(MPROTECT, p, PAGE, R | X);
    expect("rewrite via RW", call(p), i + 2);
  }
  for (int i = 0; i < 200; ++i) {
    S3(MPROTECT, p, PAGE, R | W | X); emit(p, 1000 + i); expect("rewrite via RWX", call(p), 1000 + i);
    emit(p, 2000 + i); expect("direct RWX rewrite", call(p), 2000 + i);
    S3(MPROTECT, p, PAGE, R | X); expect("after RWX->RX", call(p), 2000 + i);
  }
  /* Changes next to live code, and one range spanning code and data. */
  emit(p, 7); /* faults unless writable */
}
static void check_mprotect_more(void) {
  u8* p = map(3 * PAGE, R | W | X);
  emit(p + PAGE, 5); expect("neighbour", call(p + PAGE), 5);
  S3(MPROTECT, p, PAGE, R | W); S3(MPROTECT, p, PAGE, R); S3(MPROTECT, p, PAGE, 0); S3(MPROTECT, p, PAGE, R | W);
  emit(p + PAGE, 6); expect("SMC after neighbour change", call(p + PAGE), 6);
  S3(MPROTECT, p, 3 * PAGE, R | W | X); emit(p + PAGE, 8); expect("SMC after spanning change", call(p + PAGE), 8);

  struct { void (*h)(int); u64 flags; void (*r)(void); u64 mask; } sa = {on_segv, 0x04000000 | 0x40000000, restorer, 0};
  S4(13, 11, &sa, 0, 8);
  fault_page = p + PAGE;
  S3(MPROTECT, fault_page, PAGE, R); expect("lost X faults, then runs", call(fault_page), 8); expect("fault count", faults, 1);
  u8* q = map(PAGE, R | W); emit(q, 9); fault_page = q;   /* never executable: cached fetch-fault block */
  expect("gained X after fault", call(q), 9); expect("fault count", faults, 2);
  S3(MPROTECT, q, PAGE, R | W); expect("RX->RW faults", call(q), 9); expect("fault count", faults, 3);
}

static u8* hot;
static void bench(void) {
  const int N = 300000;
  u64 t = now(); for (int i = 0; i < N; ++i) S0(GETPPID); out("syscall "); num((now() - t) / (N / 10)); out(" ns/10calls\n");
  u8* d = map(PAGE, R | W); const int M = 50000; int work = 0;
  hot = map(64 * PAGE, R | W | X); for (int i = 0; i < 4096; ++i) emit(hot + i * 64, i);
  for (int i = 0; i < 4096; ++i) work += call(hot + i * 64);
  t = now(); for (int i = 0; i < M; ++i) S3(MPROTECT, d, PAGE, i & 1 ? R | W : R); out("mprotect_data "); num((now() - t) / M); out(" ns/call\n");
  S3(MPROTECT, hot, 64 * PAGE, R | X); for (int i = 0; i < 4096; ++i) work += call(hot + i * 64);
  t = now(); for (int r = 0; r < 20; ++r) { S3(MPROTECT, hot, 64 * PAGE, R | X); for (int i = 0; i < 4096; ++i) work += call(hot + i * 64); }
  out("mprotect_same_code "); num((now() - t) / 20000); out(" us/round\n");
  /* Many distinct blocks in random order. */
  const u64 sizes[] = {4096, 32768, 262144};
  for (int s = 0; s < 3; ++s) {
    u64 n = sizes[s]; u8* c = map(n * 32, R | W | X); for (u64 i = 0; i < n; ++i) emit(c + i * 32, i);
    u64 x = 1; for (u64 i = 0; i < n; ++i) work += call(c + i * 32);
    for (u64 i = 0; i < 2 * n; ++i) { x = x * 6364136223846793005ul + 1442695040888963407ul; work += call(c + ((x >> 33) % n) * 32); }
    t = now(); const u64 K = 2000000;
    for (u64 i = 0; i < K; ++i) { x = x * 6364136223846793005ul + 1442695040888963407ul; work += call(c + ((x >> 33) % n) * 32); }
    out("indirect_"); num(n); out(" "); num((now() - t) * 10 / K); out(" ns/10calls\n");
  }
  char b[4096]; i64 fd = S3(OPEN, "/proc/self/status", 0, 0), n = S3(READ, fd, b, 4000);
  for (i64 i = 0; i + 6 < n; ++i) if (b[i] == 'V' && b[i + 1] == 'm' && b[i + 2] == 'R' && b[i + 3] == 'S') { i64 e = i; while (b[e] != '\n') ++e; S3(WRITE, 1, b + i, e - i + 1); break; }
  if (work == 42) out("\n");
}

/* No syscall may kill the guest with SIGSYS, whatever Android's seccomp filter thinks of it.
 * Other signals come from the deliberately bad pointers and are only listed.
 * Run this one inside the app: run-as shells don't carry the filter. */
static void sweep(void) {
  static const short skip[] = {15, 34, 56, 57, 58, 60, 62, 101, 130, 153, 169, 200, 231, 234, 246, 435};
  for (int n = 0; n < 470; ++n) {
    int skipped = n >= 335 && n < 424;
    for (u64 i = 0; i < sizeof(skip) / sizeof(*skip); ++i) skipped |= skip[i] == n;
    if (skipped) continue;
    for (int pass = 0; pass < 2; ++pass) {
      const i64 a = pass ? 0 : -1;
      const i64 pid = S0(FORK);
      if (pid == 0) { sc(n, a, a, a, a, a, a); S1(EXIT, 0); }
      int status = 0; i64 done = 0; u64 delay[2] = {0, 2000000};
      for (int i = 0; i < 200 && !done; ++i) { done = S4(WAIT4, pid, &status, 1, 0); if (!done) S2(35, delay, 0); }
      if (!done) { S2(62, pid, 9); S4(WAIT4, pid, &status, 0, 0); continue; } /* blocked, as it would natively */
      if (status & 0x7f) { if ((status & 0x7f) == 31) { ++failures; out("FAIL "); } out("syscall "); num(n); out(pass ? "(0): signal " : "(-1): signal "); num(status & 0x7f); out("\n"); }
    }
  }
}

__attribute__((used)) static void run(i64* sp) {
  char** argv = (char**)(sp + 1);
  if (sp[0] > 1 && argv[1][0] == 'b') { bench(); S1(EXIT, 0); }
  if (sp[0] > 1 && argv[1][0] == 's') { sweep(); out(failures ? "SWEEP_FAILED\n" : "SWEEP_PASSED\n"); S1(EXIT, failures ? 1 : 0); }
  check_paths("/tmp"); check_paths("/dev/shm");
  i64 pid = S0(FORK);
  if (pid == 0) { check_mprotect(); S1(EXIT, failures ? 1 : 0); }
  int status = 0; S4(WAIT4, pid, &status, 0, 0);
  expect("write to RX page kills with SIGSEGV", status & 0x7f, 11);
  check_mprotect_more();
  check_descriptors();
  out(failures ? "PROBE_FAILED\n" : "PROBE_PASSED\n");
  S1(EXIT, failures ? 1 : 0);
}
__attribute__((naked, used)) void _start(void) { __asm__("mov %rsp, %rdi\nand $-16, %rsp\ncall run"); }
