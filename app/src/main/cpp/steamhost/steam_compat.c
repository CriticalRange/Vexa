// Preload library for Valve's Linux Steam client on Android, and for the Linux
// games that talk to it. Android kernels have no SysV IPC, no /tmp or /dev/shm
// and no glibc name service, so this supplies them from $VEXA_STEAM_IPC.
//
// Every process has to see the same semaphores, whatever its architecture, so
// the shared table uses fixed-size types only. Built against no headers: the
// same file is compiled for aarch64, x86_64 and i386 glibc. With VEXA_STEAM_GAME it is the
// part an emulated game needs: that one has its own root, where /tmp already works.
#define EXPORT __attribute__((visibility("default")))
#define NULL ((void *)0)
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef int i32;
typedef __SIZE_TYPE__ size_t; typedef __PTRDIFF_TYPE__ ssize_t; typedef __builtin_va_list va_list;
struct timespec { long s, ns; };
extern int *__errno_location(void);
#define errno (*__errno_location())
enum { EPERM = 1, ENOENT = 2, EINTR = 4, EAGAIN = 11, ENOMEM = 12, EEXIST = 17, EINVAL = 22, ENOSPC = 28, ERANGE = 34, ENAMETOOLONG = 36, EIDRM = 43, ETIMEDOUT = 110 };
extern long syscall(long, ...); extern void *dlsym(void *, const char *); extern char *getenv(const char *);
extern int snprintf(char *, size_t, const char *, ...); extern size_t strlen(const char *); extern int strcmp(const char *, const char *);
extern int strncmp(const char *, const char *, size_t); extern char *strchr(const char *, int); extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t); extern void *mmap(void *, size_t, int, int, int, long); extern int munmap(void *, size_t);
extern int ftruncate(int, long); extern int close(int); extern int kill(int, int); extern int getpid(void); extern int clock_gettime(int, struct timespec *);
extern void *malloc(size_t); extern void *calloc(size_t, size_t); extern void free(void *); extern long lseek(int, long, int); extern ssize_t read(int, void *, size_t);
extern int sched_yield(void); extern int pthread_mutex_lock(void *); extern int pthread_mutex_unlock(void *); extern char **environ;
#define NEXT(name) ((__typeof__(&name))({ static void *p; if (!p) p = dlsym((void *)-1L, #name); p; }))

#if defined(__aarch64__)
enum { SYS_futex = 98 }; enum { O_CREAT = 0100, O_RDWR = 2, O_CLOEXEC = 02000000, O_TMPFILE_BIT = 020000000 };
#elif defined(__x86_64__)
enum { SYS_futex = 202 }; enum { O_CREAT = 0100, O_RDWR = 2, O_CLOEXEC = 02000000, O_TMPFILE_BIT = 020000000 };
#else
enum { SYS_futex = 240 }; enum { O_CREAT = 0100, O_RDWR = 2, O_CLOEXEC = 02000000, O_TMPFILE_BIT = 020000000 };
#endif

// ---------------------------------------------------------------- paths
static const char *ipc_dir(void) { static const char *d; if (!d) { d = getenv("VEXA_STEAM_IPC"); if (!d) d = ""; } return d; }
static const char *usr_dir(void) { static const char *d; if (!d) { d = getenv("VEXA_STEAM_USR"); if (!d) d = ""; } return d; }
extern int access(const char *, int);
static int real_access(const char *p, int m) { return NEXT(access)(p, m); }
static int under(const char *p, const char *root) { size_t n = strlen(root); return !strncmp(p, root, n) && (!p[n] || p[n] == '/'); }
// Where a path of an ordinary Linux system is on the phone.
static const char *map(const char *p, char *b, size_t n) {
  if (!p || p[0] != '/') return p;
  int saved = errno, len = -1;
  if (*ipc_dir()) {
#ifdef VEXA_STEAM_GAME
    if (!strncmp(p, "/tmp/.steam", 11) || !strncmp(p, "/tmp/steam", 10)) len = snprintf(b, n, "%s/tmp%s", ipc_dir(), p + 4);
#else
    if (under(p, "/tmp")) len = snprintf(b, n, "%s/tmp%s", ipc_dir(), p + 4);
    else if (under(p, "/var/tmp")) len = snprintf(b, n, "%s/tmp%s", ipc_dir(), p + 8);
#endif
    if (len < 0 && under(p, "/dev/shm")) len = snprintf(b, n, "%s/shm%s", ipc_dir(), p + 8);
  }
  if (len < 0 && *usr_dir()) {
    if (under(p, "/usr")) len = snprintf(b, n, "%s%s", usr_dir(), p + 4);
    else if (under(p, "/bin") || under(p, "/sbin") || under(p, "/lib") || under(p, "/etc")) len = snprintf(b, n, "%s%s", usr_dir(), p);
    if (len >= 0 && (size_t)len < n && real_access(b, 0)) len = -1;
  }
  errno = saved;
  return len >= 0 && (size_t)len < n ? b : p;
}
#define M(p) map(p, (char[512]){0}, 512)
#define MODE(flags, last) int mode = 0; if (flags & (O_CREAT | O_TMPFILE_BIT)) { va_list a; __builtin_va_start(a, last); mode = __builtin_va_arg(a, int); __builtin_va_end(a); }
EXPORT int open(const char *p, int f, ...) { MODE(f, f) return NEXT(open)(M(p), f, mode); }
EXPORT int open64(const char *p, int f, ...) { MODE(f, f) return NEXT(open64)(M(p), f, mode); }
EXPORT int openat(int d, const char *p, int f, ...) { MODE(f, f) return NEXT(openat)(d, M(p), f, mode); }
EXPORT int openat64(int d, const char *p, int f, ...) { MODE(f, f) return NEXT(openat64)(d, M(p), f, mode); }
EXPORT int creat64(const char *p, u32 m) { return NEXT(creat64)(M(p), m); }
EXPORT int unlinkat(int d, const char *p, int f) { return NEXT(unlinkat)(d, M(p), f); }
EXPORT int link(const char *a, const char *b) { return NEXT(link)(M(a), M(b)); }
#define WRAP1(ret, name) EXPORT ret name(const char *p) { return NEXT(name)(M(p)); }
#define WRAP2(ret, name, T) EXPORT ret name(const char *p, T a) { return NEXT(name)(M(p), a); }
#define STAT(name) EXPORT int name(int v, const char *p, void *s) { return NEXT(name)(v, M(p), s); }
#ifdef VEXA_STEAM_GAME
EXPORT int stat(const char *p, void *s) { return NEXT(stat)(M(p), s); }
EXPORT int stat64(const char *p, void *s) { return NEXT(stat64)(M(p), s); }
EXPORT int lstat(const char *p, void *s) { return NEXT(lstat)(M(p), s); }
EXPORT int lstat64(const char *p, void *s) { return NEXT(lstat64)(M(p), s); }
#endif
STAT(__xstat) STAT(__xstat64) STAT(__lxstat) STAT(__lxstat64)
static int links_wanted(const char *p); static void *links_file(void);
EXPORT void *fopen(const char *p, const char *m) { return links_wanted(p) ? links_file() : NEXT(fopen)(M(p), m); }
EXPORT void *fopen64(const char *p, const char *m) { return links_wanted(p) ? links_file() : NEXT(fopen64)(M(p), m); }
WRAP2(int, access, int) WRAP2(int, chmod, u32)
WRAP2(int, mkdir, u32) WRAP2(int, mkfifo, u32) WRAP2(int, statfs, void *) WRAP2(int, statfs64, void *) WRAP2(int, statvfs, void *) WRAP2(int, statvfs64, void *)
EXPORT int statx(int d, const char *p, int f, u32 m, void *s) { return NEXT(statx)(d, M(p), f, m, s); }
EXPORT int __fxstatat(int v, int d, const char *p, void *s, int f) { return NEXT(__fxstatat)(v, d, M(p), s, f); }
EXPORT int __fxstatat64(int v, int d, const char *p, void *s, int f) { return NEXT(__fxstatat64)(v, d, M(p), s, f); }
EXPORT int faccessat(int d, const char *p, int m, int f) { return NEXT(faccessat)(d, M(p), m, f); }
EXPORT int symlink(const char *a, const char *b) { return NEXT(symlink)(a, M(b)); }
WRAP1(int, unlink) WRAP1(int, rmdir) WRAP1(int, remove) WRAP1(void *, opendir)
EXPORT void *freopen(const char *p, const char *m, void *f) { return NEXT(freopen)(M(p), m, f); }
EXPORT int rename(const char *a, const char *b) { return NEXT(rename)(M(a), M(b)); }
EXPORT int scandir(const char *p, void *l, void *f, void *c) { return NEXT(scandir)(M(p), l, f, c); }
EXPORT int scandir64(const char *p, void *l, void *f, void *c) { return NEXT(scandir64)(M(p), l, f, c); }
EXPORT char *realpath(const char *p, char *r) { return NEXT(realpath)(M(p), r); }
static void give_back(char *t, const char *made) { size_t n = strlen(t), m = strlen(made); while (n && m && t[n - 1] != '/') { t[n - 1] = made[m - 1]; n--; m--; } }
#define TEMPLATE(ret, name, good, call) { char b[512]; if (map(t, b, sizeof b) == t) { char *p = t; return call; } char *p = b; ret r = call; if (good) give_back(t, b); return r; }
EXPORT int mkstemp(char *t) TEMPLATE(int, mkstemp, r >= 0, NEXT(mkstemp)(p))
EXPORT int mkstemp64(char *t) TEMPLATE(int, mkstemp64, r >= 0, NEXT(mkstemp64)(p))
EXPORT int mkostemp(char *t, int f) TEMPLATE(int, mkostemp, r >= 0, NEXT(mkostemp)(p, f))
EXPORT int mkostemp64(char *t, int f) TEMPLATE(int, mkostemp64, r >= 0, NEXT(mkostemp64)(p, f))

EXPORT char *mkdtemp(char *t) { char b[512]; if (map(t, b, sizeof b) == t) return NEXT(mkdtemp)(t); if (!NEXT(mkdtemp)(b)) return NULL; give_back(t, b); return t; }
// The loader runs the program, so the kernel's link names the loader.
EXPORT ssize_t readlink(const char *p, char *b, size_t n) {
  const char *exe = getenv("VEXA_STEAM_EXE"); char own[40]; snprintf(own, sizeof own, "/proc/%d/exe", getpid());
  if (exe && p && (!strcmp(p, "/proc/self/exe") || !strcmp(p, own))) { size_t l = strlen(exe); if (l > n) l = n; memcpy(b, exe, l); return l; }
  return NEXT(readlink)(M(p), b, n);
}
// Unix sockets in /tmp, above all the X server's.
struct address { u16 family; char path[108]; };
static const void *map_address(const void *a, u32 *n, struct address *out) {
  const struct address *in = a; if (!a || *n < 3 || in->family != 1 || !in->path[0]) return a;
  char p[109]; u32 l = *n - 2; if (l > 108) l = 108; memcpy(p, in->path, l); p[l] = 0;
  char b[512]; const char *m = map(p, b, sizeof b); size_t k = strlen(m); if (m == p || k > 107) return a;
  out->family = 1; memcpy(out->path, m, k + 1); *n = 2 + k + 1; return out;
}
static void note_link(int s, const u8 *to);
EXPORT int connect(int s, const void *a, u32 n) {
  struct address t; a = map_address(a, &n, &t); int r = NEXT(connect)(s, a, n), e = errno;
  if (a && n >= 16 && *(const u16 *)a == 2 && ((const u8 *)a)[4] == 127 && (!r || e == 115)) note_link(s, a);
  errno = e; return r;
}
#ifndef VEXA_STEAM_GAME
// The client's interface can be driven from local port 8080. Every app on the phone could reach
// that, so the port becomes a socket in VEXA's private folder. It never falls back to the port.
extern int socket(int, int, int); extern int getsockname(int, void *, u32 *); extern int dup3(int, int, int);
EXPORT int bind(int s, const void *a, u32 n);
static int is_door(int s) { struct address t = { 0 }; u32 n = sizeof t - 1; int e = errno, r = *ipc_dir() && !NEXT(getsockname)(s, &t, &n) && t.family == 1 && strlen(t.path) > 5 && !strcmp(t.path + strlen(t.path) - 5, "/door"); errno = e; return r; }
static int door_name(void *a, u32 *n) { static const u8 name[16] = { 2, 0, 8080 >> 8, 8080 & 255, 127, 0, 0, 1 }; if (a && n) { memcpy(a, name, *n < 16 ? *n : 16); *n = 16; } return 0; }
static int open_door(int s) {
  struct address t = { 1 }; snprintf(t.path, sizeof t.path, "%s/door", ipc_dir()); NEXT(unlink)(t.path);
  int d = socket(1, 1 | 04000 | 02000000, 0); if (d < 0) return -1;
  int r = NEXT(bind)(d, &t, sizeof t); if (!r) r = dup3(d, s, 02000000) < 0 ? -1 : 0;
  int e = errno; close(d); errno = e; return r;
}
EXPORT int getsockname(int s, void *a, u32 *n) { return is_door(s) ? door_name(a, n) : NEXT(getsockname)(s, a, n); }
EXPORT int accept4(int s, void *a, u32 *n, int f) { if (!is_door(s)) return NEXT(accept4)(s, a, n, f); int r = NEXT(accept4)(s, NULL, NULL, f); if (r >= 0) door_name(a, n); return r; }
EXPORT int accept(int s, void *a, u32 *n) { if (!is_door(s)) return NEXT(accept)(s, a, n); int r = NEXT(accept)(s, NULL, NULL); if (r >= 0) door_name(a, n); return r; }
EXPORT int bind(int s, const void *a, u32 n) {
  const u8 *b = a; if (*ipc_dir() && b && n >= 16 && (*(const u16 *)b == 2 || *(const u16 *)b == 10) && (b[2] << 8 | b[3]) == 8080) return open_door(s);
  struct address t; a = map_address(a, &n, &t); return NEXT(bind)(s, a, n);
}
#else
EXPORT int bind(int s, const void *a, u32 n) { struct address t; a = map_address(a, &n, &t); return NEXT(bind)(s, a, n); }
#endif
EXPORT int shm_open(const char *name, int f, u32 mode) {
  if (!*ipc_dir()) return NEXT(shm_open)(name, f, mode);
  while (*name == '/') name++; char b[512]; snprintf(b, sizeof b, "%s/shm/%s", ipc_dir(), name); return NEXT(open)(b, f | O_CLOEXEC, mode);
}
EXPORT int shm_unlink(const char *name) {
  if (!*ipc_dir()) return NEXT(shm_unlink)(name);
  while (*name == '/') name++; char b[512]; snprintf(b, sizeof b, "%s/shm/%s", ipc_dir(), name); return NEXT(unlink)(b);
}

#ifndef VEXA_STEAM_GAME
// GLib aborts when AT_SECURE is not in the auxiliary vector, which happens for a program started through the loader.
extern unsigned long getauxval(unsigned long);
EXPORT unsigned long getauxval(unsigned long type) { if (type == 23) { errno = 0; return 0; } return NEXT(getauxval)(type); }
#endif

// ---------------------------------------------------------------- SysV semaphores and shared memory
enum { SETS = 1024, PER_SET = 32, UNDO = 256, SEGS = 512, LINKS = 512, MAGIC = 0x56585332 };
enum { IPC_CREAT = 01000, IPC_EXCL = 02000, IPC_NOWAIT = 04000, SEM_UNDO = 0x1000 };
struct set { i32 key, used, nsems; u32 seq, changes; i32 otime; i32 pid[PER_SET], val[PER_SET]; };
struct undo { i32 pid, set; u32 seq; i32 num, adj; };
struct seg { i32 key, used; u32 seq, size, removed; };
struct link { u32 from, to, inode, uid; u16 from_port, to_port; }; // a TCP connection inside the phone, addresses in network order
struct table { u32 magic, lock; struct undo undo[UNDO]; struct set sets[SETS]; struct seg segs[SEGS]; u32 next_link; struct link links[LINKS]; };
static long futex(u32 *w, int op, u32 v, const struct timespec *t) { return syscall(SYS_futex, w, op, v, t, NULL, 0); }
static int alive(int pid) { int e = errno, r = !kill(pid, 0) || errno == EPERM; errno = e; return r; }
static struct table *table(void) {
  static struct table *t; static u32 once[16]; if (t) return t; if (!*ipc_dir()) return NULL;
  pthread_mutex_lock(once);
  if (!t) { char b[512]; snprintf(b, sizeof b, "%s/shm/vexa-sysv", ipc_dir()); int fd = NEXT(open)(b, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    // A new file is all zero, which is the empty table.
    if (fd >= 0) { if (lseek(fd, 0, 2) >= (long)sizeof(struct table) || !ftruncate(fd, sizeof(struct table))) { void *m = mmap(NULL, sizeof(struct table), 3, 1, fd, 0); if (m != (void *)-1L) t = m; } close(fd); } }
  pthread_mutex_unlock(once); return t;
}
// The lock word is the owner's pid; a dead owner's lock is taken over.
static void lock(struct table *t) {
  u32 me = getpid(), v; int spins = 0;
  for (;;) {
    v = 0; if (__atomic_compare_exchange_n(&t->lock, &v, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
    if (++spins < 200) { sched_yield(); continue; }
    if (!alive(v) && __atomic_compare_exchange_n(&t->lock, &v, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
    futex(&t->lock, 0, v, &(struct timespec){ 0, 2000000 });
  }
}
static void unlock(struct table *t) { __atomic_store_n(&t->lock, 0, __ATOMIC_RELEASE); futex(&t->lock, 1, 1, NULL); }
static void changed(struct set *s) { __atomic_add_fetch(&s->changes, 1, __ATOMIC_RELEASE); futex(&s->changes, 1, 0x7fffffff, NULL); }
static void apply_undo(struct table *t, int pid) { // pid 0: of every process that is gone
  for (int i = 0; i < UNDO; i++) { struct undo *u = &t->undo[i]; if (!u->pid || (pid ? u->pid != pid : alive(u->pid))) continue;
    struct set *s = &t->sets[u->set]; if (s->used && s->seq == u->seq && u->adj) { s->val[u->num] += u->adj; if (s->val[u->num] < 0) s->val[u->num] = 0; changed(s); } u->pid = 0; }
}
static int add_undo(struct table *t, int set, int num, int adj) {
  struct undo *free_one = NULL; int me = getpid();
  for (int i = 0; i < UNDO; i++) { struct undo *u = &t->undo[i]; if (!u->pid) { if (!free_one) free_one = u; continue; }
    if (u->pid == me && u->set == set && u->num == num && u->seq == t->sets[set].seq) { u->adj += adj; if (!u->adj) u->pid = 0; return 0; } }
  if (!free_one) return -1; *free_one = (struct undo){ me, set, t->sets[set].seq, num, adj }; return 0;
}
__attribute__((destructor)) static void leave(void) { struct table *t = *ipc_dir() ? table() : NULL; if (t) { lock(t); apply_undo(t, getpid()); unlock(t); } }
#define FAIL(e) do { errno = (e); return -1; } while (0)
static struct set *find_set(struct table *t, int id) { int i = id & 0xffff; if (id < 0 || i >= SETS) return NULL; struct set *s = &t->sets[i]; return s->used && (s->seq & 0x7fff) == (u32)id >> 16 ? s : NULL; }
EXPORT int semget(i32 key, int n, int flags) {
  struct table *t = table(); if (!t) FAIL(ENOSPC); if (n < 0 || n > PER_SET) FAIL(EINVAL);
  lock(t); int i, slot = -1, r = -1, e = 0;
  for (i = 0; i < SETS; i++) { struct set *s = &t->sets[i]; if (!s->used) { if (slot < 0) slot = i; } else if (key && s->key == key) break; }
  if (i < SETS) { if ((flags & IPC_CREAT) && (flags & IPC_EXCL)) e = EEXIST; else if (n > t->sets[i].nsems) e = EINVAL; else r = i | (t->sets[i].seq & 0x7fff) << 16; }
  else if (key && !(flags & IPC_CREAT)) e = ENOENT; else if (!n) e = EINVAL; else if (slot < 0) e = ENOSPC;
  else { struct set *s = &t->sets[slot]; u32 q = s->seq + 1; memset(s->val, 0, sizeof s->val); memset(s->pid, 0, sizeof s->pid); s->key = key; s->nsems = n; s->seq = q; s->otime = 0; s->used = 1; r = slot | (q & 0x7fff) << 16; }
  unlock(t); if (e) FAIL(e); return r;
}
struct sembuf { u16 num; short op, flg; };
EXPORT int semtimedop(int id, struct sembuf *ops, size_t n, const struct timespec *limit) {
  struct table *t = table(); if (!t || !n || n > 64) FAIL(EINVAL);
  struct timespec now, end = { 0, 0 }; if (limit) { clock_gettime(1, &end); end.s += limit->s; end.ns += limit->ns; if (end.ns >= 1000000000) { end.s++; end.ns -= 1000000000; } }
  for (;;) {
    lock(t); struct set *s = find_set(t, id); int block = -1, e = 0; if (!s) { unlock(t); FAIL(EINVAL); }
    i32 v[PER_SET]; memcpy(v, s->val, sizeof v); u32 seen = s->changes;
    for (size_t i = 0; i < n && !e && block < 0; i++) { struct sembuf *o = &ops[i]; if (o->num >= s->nsems) { e = 27; break; }
      if (o->op ? v[o->num] + o->op < 0 : v[o->num] != 0) block = i; else if ((v[o->num] += o->op) > 32767) e = ERANGE; }
    if (!e && block < 0) { for (size_t i = 0; i < n; i++) { s->pid[ops[i].num] = getpid(); if (ops[i].flg & SEM_UNDO && ops[i].op) add_undo(t, id & 0xffff, ops[i].num, -ops[i].op); }
      int c = 0; for (int i = 0; i < s->nsems; i++) c |= v[i] != s->val[i]; memcpy(s->val, v, sizeof v); clock_gettime(0, &now); s->otime = now.s; if (c) changed(s); unlock(t); return 0; }
    if (!e && (ops[block].flg & IPC_NOWAIT)) { u32 before = s->changes; apply_undo(t, 0); int again = s->changes != before; unlock(t); if (again) continue; FAIL(EAGAIN); }
    unlock(t); if (e) FAIL(e);
    // Wake twice a second to notice owners that died without giving back.
    struct timespec w = { 0, 500000000 };
    if (limit) { clock_gettime(1, &now); long long left = (end.s - now.s) * 1000000000ll + end.ns - now.ns; if (left <= 0) FAIL(EAGAIN); if (left < w.ns) w.ns = left; }
    long r = futex(&s->changes, 0, seen, &w);
    if (r < 0 && errno == EINTR) return -1;
    if (r < 0 && errno == ETIMEDOUT) { lock(t); apply_undo(t, 0); unlock(t); }
    if (!find_set(t, id)) FAIL(EIDRM);
  }
}
EXPORT int semop(int id, struct sembuf *o, size_t n) { return semtimedop(id, o, n, NULL); }
union semun { int val; void *buf; u16 *array; };
EXPORT int semctl(int id, int num, int cmd, ...) {
  va_list a; __builtin_va_start(a, cmd); union semun u = __builtin_va_arg(a, union semun); __builtin_va_end(a);
  struct table *t = table(); if (!t) FAIL(EINVAL); cmd &= 0xff; lock(t); struct set *s = find_set(t, id); int r = 0;
  if (!s || ((cmd == 11 || cmd == 12 || cmd == 14 || cmd == 15 || cmd == 16) && (num < 0 || num >= s->nsems))) { unlock(t); FAIL(EINVAL); }
  switch (cmd) {
  case 0: s->used = 0; changed(s); break;                                                        // IPC_RMID
  case 1: break;                                                                                 // IPC_SET
  case 2: { int w = sizeof(long); char *b = u.buf; memset(b, 0, w == 8 ? 104 : 64); *(i32 *)b = s->key; *(long *)(b + (w == 8 ? 48 : 36)) = s->otime; *(unsigned long *)(b + (w == 8 ? 80 : 52)) = s->nsems; break; } // IPC_STAT
  case 11: r = s->pid[num]; break; case 12: r = s->val[num]; break;                              // GETPID, GETVAL
  case 13: for (int i = 0; i < s->nsems; i++) u.array[i] = s->val[i]; break;                     // GETALL
  case 14: case 15: break;                                                                       // GETNCNT, GETZCNT
  case 16: s->val[num] = u.val; for (int i = 0; i < UNDO; i++) if (t->undo[i].set == (id & 0xffff) && t->undo[i].num == num) t->undo[i].pid = 0; changed(s); break; // SETVAL
  case 17: for (int i = 0; i < s->nsems; i++) s->val[i] = u.array[i]; changed(s); break;         // SETALL
  default: unlock(t); FAIL(EINVAL); }
  unlock(t); return r;
}
// ---------------------------------------------------------------- connections inside the phone
// The client only accepts its own browser on its local port and asks lsof who is at the other end.
// Android keeps /proc/net/tcp from apps, so every process notes the local connections it makes.
extern int getsockname(int, void *, u32 *); extern u32 getuid(void); extern void *tmpfile(void); extern int fprintf(void *, const char *, ...); extern void rewind(void *); extern unsigned long strtoul(const char *, char **, int);
static void note_link(int s, const u8 *to) {
  struct table *t = table(); u8 from[28] = { 0 }; u32 n = 28; char p[40], b[64]; if (!t || getsockname(s, from, &n)) return;
  snprintf(p, sizeof p, "/proc/self/fd/%d", s); ssize_t l = NEXT(readlink)(p, b, sizeof b - 1); if (l < 9 || strncmp(b, "socket:[", 8)) return; b[l] = 0;
  struct link c = { *(u32 *)(from + 4), *(u32 *)(to + 4), strtoul(b + 8, NULL, 10), getuid(), from[2] << 8 | from[3], to[2] << 8 | to[3] };
  lock(t); t->links[t->next_link++ % LINKS] = c; unlock(t);
}
static int links_wanted(const char *p) { return p && *ipc_dir() && !strcmp(p, "/proc/net/tcp"); }
static void *links_file(void) {
  struct table *t = table(); char b[512]; snprintf(b, sizeof b, "%s/tmp/net-%d", ipc_dir(), getpid()); void *f = NEXT(fopen)(b, "w+"); if (!f) return NULL; NEXT(unlink)(b);
  fprintf(f, "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode                                                     \n");
  if (t) { lock(t); for (int i = 0, n = 0; i < LINKS; i++) { struct link *c = &t->links[i]; if (c->inode) fprintf(f, "%4d: %08X:%04X %08X:%04X 01 00000000:00000000 00:00000000 00000000 %5u        0 %u 1 0000000000000000 20 4 30 10 -1\n", n++, c->from, c->from_port, c->to, c->to_port, c->uid, c->inode); } unlock(t); }
  rewind(f); return f;
}

static struct { void *at; size_t size; } attached[256]; static u32 attach_lock[16];
static void seg_path(char *b, size_t n, int i, u32 seq) { snprintf(b, n, "%s/shm/vexa-seg-%d-%u", ipc_dir(), i, seq); }
static struct seg *find_seg(struct table *t, int id) { int i = id & 0xffff; if (id < 0 || i >= SEGS) return NULL; struct seg *s = &t->segs[i]; return s->used && (s->seq & 0x7fff) == (u32)id >> 16 ? s : NULL; }
EXPORT int shmget(i32 key, size_t size, int flags) {
  struct table *t = table(); if (!t) FAIL(ENOSPC); lock(t); int i, slot = -1, r = -1, e = 0;
  for (i = 0; i < SEGS; i++) { struct seg *s = &t->segs[i]; if (!s->used) { if (slot < 0) slot = i; } else if (key && s->key == key) break; }
  if (i < SEGS) { if ((flags & IPC_CREAT) && (flags & IPC_EXCL)) e = EEXIST; else if (size > t->segs[i].size) e = EINVAL; else r = i | (t->segs[i].seq & 0x7fff) << 16; }
  else if (key && !(flags & IPC_CREAT)) e = ENOENT; else if (!size || size > 0x7fffffff) e = EINVAL; else if (slot < 0) e = ENOSPC;
  else { struct seg *s = &t->segs[slot]; u32 q = s->seq + 1; char b[512]; seg_path(b, sizeof b, slot, q); int fd = NEXT(open)(b, O_RDWR | O_CREAT | 01000 | O_CLOEXEC, 0600);
    if (fd < 0 || ftruncate(fd, size)) e = ENOMEM; else { *s = (struct seg){ key, 1, q, size, 0 }; r = slot | (q & 0x7fff) << 16; } if (fd >= 0) close(fd); }
  unlock(t); if (e) FAIL(e); return r;
}
EXPORT void *shmat(int id, const void *at, int flags) {
  struct table *t = table(); char b[512]; size_t size = 0; if (t) { lock(t); struct seg *s = find_seg(t, id); if (s) { size = s->size; seg_path(b, sizeof b, id & 0xffff, s->seq); } unlock(t); }
  if (!size) { errno = EINVAL; return (void *)-1L; }
  int fd = NEXT(open)(b, O_RDWR | O_CLOEXEC, 0); if (fd < 0) return (void *)-1L;
  void *m = mmap((void *)at, size, flags & 010000 ? 1 : 3, at ? 0x11 : 1, fd, 0); close(fd); if (m == (void *)-1L) return m;
  pthread_mutex_lock(attach_lock); for (int i = 0; i < 256; i++) if (!attached[i].at) { attached[i].at = m; attached[i].size = size; break; } pthread_mutex_unlock(attach_lock); return m;
}
EXPORT int shmdt(const void *at) {
  size_t size = 0; pthread_mutex_lock(attach_lock); for (int i = 0; i < 256; i++) if (at && attached[i].at == at) { size = attached[i].size; attached[i].at = NULL; break; } pthread_mutex_unlock(attach_lock);
  if (!size) FAIL(EINVAL); return munmap((void *)at, size);
}
EXPORT int shmctl(int id, int cmd, void *buf) {
  struct table *t = table(); if (!t) FAIL(EINVAL); lock(t); struct seg *s = find_seg(t, id); if (!s) { unlock(t); FAIL(EINVAL); } cmd &= 0xff;
  if (cmd == 0) { char b[512]; seg_path(b, sizeof b, id & 0xffff, s->seq); NEXT(unlink)(b); s->used = 0; } // those attached keep it, as with the kernel
  else if (cmd == 2) { int w = sizeof(long); memset(buf, 0, w == 8 ? 112 : 84); *(i32 *)buf = s->key; *(size_t *)((char *)buf + (w == 8 ? 48 : 36)) = s->size; }
  unlock(t); return 0;
}

extern int dprintf(int, const char *, ...);
#define TRACE(...) do { if (getenv("VEXA_STEAM_TRACE")) dprintf(2, "[compat] " __VA_ARGS__); } while (0)

#ifndef VEXA_STEAM_GAME
// ---------------------------------------------------------------- names: $VEXA_DNS holds the phone's DNS servers
extern int socket(int, int, int); extern ssize_t send(int, const void *, size_t, int); extern ssize_t recv(int, void *, size_t, int);
extern int inet_pton(int, const char *, void *); extern const char *inet_ntop(int, const void *, char *, u32); struct pollfd { int fd; short events, revents; }; extern int poll(struct pollfd *, unsigned long, int);
struct addrinfo { int flags, family, type, protocol; u32 addrlen; void *a, *b; struct addrinfo *next; };
extern void freeaddrinfo(struct addrinfo *);
static int numeric(const char *h) { u8 x[16]; return inet_pton(2, h, x) == 1 || inet_pton(10, h, x) == 1; }
// The IPv4 addresses of a host; 0 when there are none or nobody answered.
static int resolve(const char *host, u8 (*out)[4], int max) {
  u8 q[300] = { 0, 0, 1, 0, 0, 1 }, r[1500]; size_t n = 12, hl = strlen(host); if (!hl || hl > 253) return 0;
  struct timespec now; clock_gettime(1, &now); q[0] = now.ns >> 8; q[1] = now.ns >> 16;
  for (const char *p = host; *p;) { const char *d = strchr(p, '.'); size_t l = d ? (size_t)(d - p) : strlen(p); if (!l || l > 63) break; q[n++] = l; memcpy(q + n, p, l); n += l; p += l; if (*p) p++; }
  q[n++] = 0; q[n++] = 0; q[n++] = 1; q[n++] = 0; q[n++] = 1;
  const char *servers = getenv("VEXA_DNS"); if (!servers || !*servers) return 0;
  for (int round = 0; round < 3; round++) for (const char *s = servers; *s;) {
    char ip[64]; const char *c = strchr(s, ','); size_t l = c ? (size_t)(c - s) : strlen(s); if (l >= sizeof ip) l = sizeof ip - 1; memcpy(ip, s, l); ip[l] = 0; s += l; if (*s) s++;
    u8 a[28] = { 0 }; int v6 = strchr(ip, ':') != NULL; *(u16 *)a = v6 ? 10 : 2; a[3] = 53; if (inet_pton(v6 ? 10 : 2, ip, a + (v6 ? 8 : 4)) != 1) continue;
    int fd = socket(v6 ? 10 : 2, 2 | O_CLOEXEC, 0); if (fd < 0) continue;
    ssize_t got = -1; if (!NEXT(connect)(fd, a, v6 ? 28 : 16) && send(fd, q, n, 0) == (ssize_t)n) { struct pollfd p = { fd, 1, 0 }; if (poll(&p, 1, 1500 + 1500 * round) > 0) got = recv(fd, r, sizeof r, 0); }
    TRACE("dns %s from %s: %ld bytes, errno %d\n", host, ip, (long)got, errno); close(fd); if (got < 12 || r[0] != q[0] || r[1] != q[1]) continue;
    int answers = r[6] << 8 | r[7], found = 0; ssize_t at = n;
    while (answers-- > 0 && at + 12 <= got && found < max) { while (at < got && r[at] && (r[at] & 0xc0) != 0xc0) at += r[at] + 1; if (at >= got) break; at += r[at] ? 2 : 1; if (at + 10 > got) break;
      int type = r[at] << 8 | r[at + 1], len = r[at + 8] << 8 | r[at + 9]; at += 10; if (at + len > got) break; if (type == 1 && len == 4) memcpy(out[found++], r + at, 4); at += len; }
    return found;
  }
  return 0;
}
EXPORT int getaddrinfo(const char *host, const char *service, const struct addrinfo *hints, struct addrinfo **out) {
  if (!host || !getenv("VEXA_DNS") || numeric(host) || (hints && hints->flags & 4)) return NEXT(getaddrinfo)(host, service, hints, out);
  if (!strcmp(host, "localhost")) return NEXT(getaddrinfo)(hints && hints->family == 10 ? "::1" : "127.0.0.1", service, hints, out);
  if (hints && hints->family == 10 && !(hints->flags & 8)) return -2;
  u8 a[16][4]; int n = resolve(host, a, 16); TRACE("getaddrinfo %s: %d addresses, family %d flags %x\n", host, n, hints ? hints->family : 0, hints ? hints->flags : 0); struct addrinfo *first = NULL, **tail = &first; if (!n) return -2;
  for (int i = 0; i < n; i++) { char ip[32]; inet_ntop(2, a[i], ip, sizeof ip); struct addrinfo *one; if (NEXT(getaddrinfo)(ip, service, hints, &one)) continue; *tail = one; while (*tail) tail = &(*tail)->next; }
  if (!first) return -2; *out = first; return 0;
}
EXPORT void *gethostbyname(const char *host) {
  u8 a[1][4]; char ip[32]; if (host && getenv("VEXA_DNS") && !numeric(host)) { if (!strcmp(host, "localhost")) host = "127.0.0.1"; else { if (!resolve(host, a, 1)) return NULL; host = inet_ntop(2, a[0], ip, sizeof ip); } }
  return NEXT(gethostbyname)(host);
}

// ---------------------------------------------------------------- starting other programs
// Programs for glibc name /lib/ld-linux-aarch64.so.1, which Android does not have.
static int needs_loader(const char *p) { u8 h[20]; int fd = NEXT(open)(p, O_CLOEXEC, 0); if (fd < 0) return 0; int ok = read(fd, h, 20) == 20 && h[0] == 0x7f && h[1] == 'E' && h[18] == 183; close(fd); return ok; }
extern int execve(const char *, char *const *, char *const *);
static int run(const char *p, char *const *argv, char *const *env) {
  const char *loader = getenv("VEXA_STEAM_LOADER"), *glibc = getenv("VEXA_STEAM_GLIBC"); p = M(p);
  if (!env) env = environ;
  int n = 0, m = 0; while (argv[n]) n++; while (env[m]) m++;
  // A terminal window with a warning. Nobody can answer it in a game.
  size_t l = strlen(p); if (l > 13 && !strcmp(p + l - 13, "/steam_msg.sh")) { static char *const nothing[] = { "true", NULL }; p = "/system/bin/true"; argv = nothing; n = 1; }
  if (!loader || under(p, "/system") || under(p, "/apex")) { // Android's programs cannot load glibc libraries
    char **clean = __builtin_alloca((m + 1) * sizeof *clean); int c = 0;
    for (int i = 0; i < m; i++) if (strncmp(env[i], "LD_PRELOAD=", 11) && strncmp(env[i], "LD_LIBRARY_PATH=", 16)) clean[c++] = env[i];
    clean[c] = NULL; return NEXT(execve)(p, argv, loader ? clean : env);
  }
  char **a = __builtin_alloca((n + 6) * sizeof *a), **e = __builtin_alloca((m + 3) * sizeof *e), exe[560], libc[560]; const char *program = p; int k = 0;
  // Scripts of the client clear LD_LIBRARY_PATH for the system's programs; here those are the client's own.
  const char *given = NULL; for (int i = 0; i < m; i++) if (!strncmp(env[i], "LD_LIBRARY_PATH=", 16)) given = env[i] + 16;
  size_t room = (given ? strlen(given) : 0) + strlen(usr_dir()) + 32; char *libs = __builtin_alloca(room); snprintf(libs, room, "%s%s%s/lib/aarch64-linux-gnu", given ? given : "", given && *given ? ":" : "", usr_dir());
  char line[256] = { 0 }; int fd = NEXT(open)(p, O_CLOEXEC, 0); if (fd >= 0) { ssize_t g = read(fd, line, 255); (void)g; close(fd); }
  if (line[0] == '#' && line[1] == '!') { // a script: run its interpreter from the client's own programs
    char *i = line + 2; while (*i == ' ') i++; char *end = i; while (*end && *end != '\n' && *end != ' ') end++; *end = 0; char *base = i; for (char *c = i; *c; c++) if (*c == '/') base = c + 1;
    char *b = __builtin_alloca(512); snprintf(b, 512, "%s/bin/%s", usr_dir(), strcmp(base, "env") ? base : "bash"); if (real_access(b, 0)) snprintf(b, 512, "%s/bin/bash", usr_dir()); a[k++] = (char *)loader; a[k++] = (char *)"--library-path"; a[k++] = libs; a[k++] = b; a[k++] = (char *)p; program = b;
  } else if (needs_loader(p)) { a[k++] = (char *)loader; a[k++] = (char *)"--library-path"; a[k++] = libs; a[k++] = (char *)p; }
  else return NEXT(execve)(p, argv, env);
  for (int i = 1; i < n; i++) a[k++] = argv[i]; a[k] = NULL;
  int c = 0; for (int i = 0; i < m; i++) if (strncmp(env[i], "VEXA_STEAM_EXE=", 15) && strncmp(env[i], "VEXA_STEAM_GLIBC=", 17)) e[c++] = env[i];
  if (glibc) { snprintf(libc, sizeof libc, "VEXA_STEAM_GLIBC=%s", glibc); e[c++] = libc; }
  snprintf(exe, sizeof exe, "VEXA_STEAM_EXE=%s", program); e[c++] = exe; e[c] = NULL;
  return NEXT(execve)(loader, a, e);
}
EXPORT int execve(const char *p, char *const *a, char *const *e) { return run(p, a, e); }
EXPORT int execv(const char *p, char *const *a) { return run(p, a, environ); }
EXPORT int execvpe(const char *f, char *const *a, char *const *e) {
  if (strchr(f, '/')) return run(f, a, e);
  const char *path = getenv("PATH"); char b[512]; if (!path) path = "/system/bin";
  while (*path) { const char *c = strchr(path, ':'); size_t l = c ? (size_t)(c - path) : strlen(path); snprintf(b, sizeof b, "%.*s/%s", (int)l, path, f); if (!real_access(b, 1)) return run(b, a, e); path += l; if (*path) path++; }
  errno = ENOENT; return -1;
}
EXPORT int execvp(const char *f, char *const *a) { return execvpe(f, a, environ); }
#define ARGS(first, count) char *a[256]; { va_list v; __builtin_va_start(v, first); a[0] = (char *)first; int i = 0; while (a[i] && i < 255) a[++i] = __builtin_va_arg(v, char *); a[i] = NULL; __builtin_va_end(v); }
EXPORT int execl(const char *p, const char *first, ...) { ARGS(first, 0) return run(p, a, environ); }
EXPORT int execlp(const char *p, const char *first, ...) { ARGS(first, 0) return execvpe(p, a, environ); }
// /bin/sh: the client only asks it for small things (lsb_release, xdg-open, ...).
extern int fork(void); extern int waitpid(int, int *, int); extern void _exit(int) __attribute__((noreturn)); extern int pipe(int *); extern int dup2(int, int); extern void *fdopen(int, const char *); extern int fclose(void *); extern int fileno(void *);
static int shell(const char *command) { char *a[] = { (char *)"sh", (char *)"-c", (char *)command, NULL }; return execvpe("bash", a, environ); }
EXPORT int system(const char *command) {
  if (!command) return 1; int pid = fork(), status = -1; if (!pid) { shell(command); _exit(127); }
  while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {} return status;
}
static struct { void *file; int pid; } pipes[64];
EXPORT void *popen(const char *command, const char *mode) {
  int p[2], reading = mode[0] == 'r'; if (pipe(p)) return NULL; int pid = fork();
  if (!pid) { dup2(p[reading], reading); close(p[0]); close(p[1]); shell(command); _exit(127); }
  close(p[reading]); if (pid < 0) { close(p[!reading]); return NULL; }
  void *f = fdopen(p[!reading], reading ? "r" : "w"); pthread_mutex_lock(attach_lock); for (int i = 0; i < 64; i++) if (!pipes[i].file) { pipes[i].file = f; pipes[i].pid = pid; break; } pthread_mutex_unlock(attach_lock); return f;
}
EXPORT int pclose(void *f) {
  int pid = -1, status = -1; pthread_mutex_lock(attach_lock); for (int i = 0; i < 64; i++) if (pipes[i].file == f) { pid = pipes[i].pid; pipes[i].file = NULL; break; } pthread_mutex_unlock(attach_lock);
  fclose(f); while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR) {} return status;
}

// ---------------------------------------------------------------- SIGSYS stays with steam_loader.c
// Android kills an app for some system calls. The loader answers them, so its handler has to stay.
struct sigset { unsigned long bits[1024 / 8 / sizeof(long)]; };
extern int sigprocmask(int, const struct sigset *, struct sigset *); extern int pthread_sigmask(int, const struct sigset *, struct sigset *);
#define SIGSYS_BIT (1ul << 30)
static const struct sigset *without_sigsys(int how, const struct sigset *s, struct sigset *copy) { if (!s || how == 1 || !(s->bits[0] & SIGSYS_BIT)) return s; *copy = *s; copy->bits[0] &= ~SIGSYS_BIT; return copy; }
EXPORT int sigprocmask(int how, const struct sigset *s, struct sigset *old) { struct sigset c; return NEXT(sigprocmask)(how, without_sigsys(how, s, &c), old); }
EXPORT int pthread_sigmask(int how, const struct sigset *s, struct sigset *old) { struct sigset c; return NEXT(pthread_sigmask)(how, without_sigsys(how, s, &c), old); }

// ---------------------------------------------------------------- VEXA_STEAM_TRACE=1: say where a process died
#if defined(__aarch64__)
struct sigaction64 { void (*handler)(int, int *, char *); u32 mask[32]; int flags; void (*restorer)(void); };
extern int sigaction(int, const struct sigaction64 *, struct sigaction64 *); extern int raise(int);
static void name_address(const char *what, size_t at) {
  char b[8192]; int fd = NEXT(open)("/proc/self/maps", 0, 0); size_t used = 0; ssize_t g; char *found = NULL; size_t base = 0;
  while (!found && (g = read(fd, b + used, sizeof b - 1 - used)) > 0) { used += g; b[used] = 0; char *l = b, *e;
    while ((e = strchr(l, '\n'))) { *e = 0; size_t v[3] = { 0 }; char *c = l; for (int i = 0; i < 2; i++) { for (; *c && *c != '-' && *c != ' '; c++) v[i] = v[i] * 16 + (*c > '9' ? *c - 'a' + 10 : *c - '0'); if (*c) c++; }
      if (at >= v[0] && at < v[1]) { while (*c && *c != ' ') c++; while (*c == ' ') c++; for (; *c && *c != ' '; c++) v[2] = v[2] * 16 + (*c > '9' ? *c - 'a' + 10 : *c - '0'); base = at - v[0] + v[2]; found = strchr(c, '/'); if (!found) found = (char *)"(no file)"; break; }
      l = e + 1; }
    if (!found) { used = strlen(l); for (size_t i = 0; i <= used; i++) b[i] = l[i]; } }
  close(fd); dprintf(2, "[compat]   %s %lx = %s + 0x%lx\n", what, at, found ? found : "?", base);
}
static void died(int sig, int *info, char *context) {
  size_t *r = (size_t *)(context + 176 + 8); // x0..x30, sp, pc in the kernel's ucontext
  dprintf(2, "[compat] pid %d signal %d code %d address %lx x0 %lx x8 %lx %s\n", getpid(), sig, info[2], *(size_t *)(info + 4), r[0], r[8], getenv("VEXA_STEAM_EXE"));
  name_address("pc", r[32]); name_address("lr", r[30] & 0x7fffffffffull); size_t *f = (size_t *)r[29];
  for (int i = 0; i < 14 && f && !((size_t)f & 7); i++) { int p[2]; if (pipe(p)) break; extern ssize_t write(int, const void *, size_t); size_t v[2]; int ok = write(p[1], f, 16) == 16 && read(p[0], v, 16) == 16; close(p[0]); close(p[1]); if (!ok || !v[1]) break; name_address("from", v[1] & 0x7fffffffffull); if (v[0] <= (size_t)f) break; f = (size_t *)v[0]; }
  struct sigaction64 d = { 0 }; NEXT(sigaction)(sig, &d, NULL); raise(sig);
}
__attribute__((constructor)) static void watch(void) {
  if (!getenv("VEXA_STEAM_TRACE")) return; struct sigaction64 a = { 0 }; a.handler = died; a.flags = 4 | 0x08000000;
  static const int sigs[] = { 4, 5, 6, 7, 8, 11 }; for (int i = 0; i < 6; i++) NEXT(sigaction)(sigs[i], &a, NULL);
}
// Chromium puts the default actions back when it starts.
EXPORT int sigaction(int sig, const struct sigaction64 *a, struct sigaction64 *old) {
  if (sig == 31) a = NULL;
  if (a && getenv("VEXA_STEAM_TRACE") && sig < 32 && (1u << sig & (1u << 4 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 8 | 1u << 11))) a = NULL;
  return NEXT(sigaction)(sig, a, old);
}
#endif
extern void exit(int) __attribute__((noreturn));
EXPORT void _exit(int code) { TRACE("pid %d _exit(%d) %s\n", getpid(), code, getenv("VEXA_STEAM_EXE")); NEXT(_exit)(code); __builtin_unreachable(); }
EXPORT void exit(int code) { TRACE("pid %d exit(%d) %s\n", getpid(), code, getenv("VEXA_STEAM_EXE")); NEXT(exit)(code); __builtin_unreachable(); }
#endif
