// Preloaded into every process of Proton VEXA (native ARM64 Wine).
//
// An app that targets API 29 or newer may map code from its own data directory but not execve() a
// file there. Wine starts itself again for the server and for each Windows process, so those starts
// go through /system/bin/linker64, which may be executed and loads the program for us. What a
// program can notice about that detour (/proc/self/exe, argv[0], the process name) is put right here.
//
// It also covers three other differences between Android and the system Wine was written for:
// private file pages that were written to may not become executable, some system calls end in
// SIGSYS instead of ENOSYS, and the bundled X11 libraries look below another app's directory.
//
//   VEXA_WINE_ROOT    directory that stands in for the libraries' built-in prefix
//   VEXA_X11_SOCKET   socket of our X server
//   VEXA_EXEC_TRACE=1 report redirected starts and replaced system calls on stderr
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <ucontext.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))
#define LINKER "/system/bin/linker64"
#define FOREIGN_PREFIX "/data/data/com.termux/files/usr"
#define REAL(name) ((__typeof__(&name))real_function(#name))

extern char **environ;

static char self_path[PATH_MAX];
static char wine_root[PATH_MAX];
static char x11_socket[sizeof(((struct sockaddr_un *)0)->sun_path)];
static char preload[PATH_MAX];
static bool tracing;

static void *real_function(const char *name) {
    return dlsym(RTLD_NEXT, name);
}

static void trace(const char *format, ...) {
    if (!tracing) return;
    char line[1024];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (length > 0) write(2, line, length < (int)sizeof line ? (size_t)length : sizeof line - 1);
}

// --- starting programs -------------------------------------------------------------------------

enum target { TARGET_SYSTEM, TARGET_ELF, TARGET_PRELOADER, TARGET_SCRIPT };

struct start {
    const char *path;
    char **argv;
    char **envp;
    // Storage behind the three above.
    char resolved[PATH_MAX];
    char name[PATH_MAX];
    char shebang[256];
};

// Where the kernel would refuse the file: app data, but not the libraries installed with the APK.
static bool needs_linker(const char *path) {
    return !strncmp(path, "/data/", 6) && strncmp(path, "/data/app/", 10) != 0;
}

static enum target inspect(const char *path, char *shebang, size_t size) {
    unsigned char head[256] = {0};
    const int fd = syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return TARGET_SYSTEM;
    const ssize_t count = read(fd, head, sizeof head - 1);
    close(fd);
    if (count >= (ssize_t)sizeof(Elf64_Ehdr) && !memcmp(head, ELFMAG, SELFMAG) &&
        ((Elf64_Ehdr *)head)->e_machine == EM_AARCH64) return ((Elf64_Ehdr *)head)->e_type == ET_EXEC ? TARGET_PRELOADER : TARGET_ELF;
    if (count > 2 && head[0] == '#' && head[1] == '!') {
        snprintf(shebang, size, "%s", (char *)head + 2);
        shebang[strcspn(shebang, "\r\n")] = 0;
        return TARGET_SCRIPT;
    }
    return TARGET_SYSTEM;
}

static bool is_variable(const char *entry, const char *name) {
    const size_t length = strlen(name);
    return !strncmp(entry, name, length) && entry[length] == '=';
}

static size_t count_of(char *const *list) {
    size_t count = 0;
    while (list && list[count]) ++count;
    return count;
}

// Returns a malloc'd array; the strings stay with their owners. The caller may be a forked child of
// a threaded process, but so are Wine's own callers, which allocate there too.
static char **environment_for(char *const *envp, bool ours, char *preload_entry, char *argv0_entry) {
    const size_t count = count_of(envp);
    char **result = malloc((count + 3) * sizeof *result);
    if (!result) return NULL;
    size_t used = 0;
    bool have_preload = false;
    for (size_t i = 0; i < count; ++i) {
        if (is_variable(envp[i], "VEXA_ARGV0")) continue;
        // Android's own programs must not load our libraries.
        if (!ours && (is_variable(envp[i], "LD_PRELOAD") || is_variable(envp[i], "LD_LIBRARY_PATH"))) continue;
        if (is_variable(envp[i], "LD_PRELOAD")) have_preload = true;
        result[used++] = envp[i];
    }
    if (ours && !have_preload && preload[0]) result[used++] = preload_entry;
    if (ours && argv0_entry) result[used++] = argv0_entry;
    result[used] = NULL;
    return result;
}

static int prepare(struct start *start, const char *path, char *const *argv, char *const *envp) {
    static _Thread_local char preload_entry[PATH_MAX + 16];
    if (!path || !argv) { errno = EFAULT; return -1; }
    start->path = path;
    start->argv = NULL;
    snprintf(preload_entry, sizeof preload_entry, "LD_PRELOAD=%s", preload);
    if (!REAL(realpath)(strcmp(path, "/proc/self/exe") ? path : self_path, start->resolved)) return -1;

    size_t count = count_of(argv);
    enum target kind = needs_linker(start->resolved)
        ? inspect(start->resolved, start->shebang, sizeof start->shebang) : TARGET_SYSTEM;
    if (kind == TARGET_PRELOADER && count > 1) {
        // wine-preloader is static, which the linker cannot load. It only keeps low addresses free
        // for Windows programs, and Android puts nothing there; start the program it would start.
        ++argv;
        --count;
        if (!REAL(realpath)(argv[0], start->resolved)) return -1;
        kind = inspect(start->resolved, start->shebang, sizeof start->shebang);
    }
    if (kind == TARGET_SYSTEM || kind == TARGET_PRELOADER) {
        start->envp = environment_for(envp, false, preload_entry, NULL);
        return start->envp ? 0 : -1;
    }
    start->argv = malloc((count + 5) * sizeof *start->argv);
    if (!start->argv) return -1;
    size_t used = 0;
    if (kind == TARGET_SCRIPT) {
        char *interpreter = start->shebang + strspn(start->shebang, " \t");
        char *option = interpreter + strcspn(interpreter, " \t");
        if (*option) { *option++ = 0; option += strspn(option, " \t"); }
        // /bin/sh, /usr/bin/env and friends live in /system/bin here.
        const char *base = strrchr(interpreter, '/');
        snprintf(start->name, sizeof start->name, "/system/bin/%s", base ? base + 1 : interpreter);
        start->path = start->name;
        start->argv[used++] = start->name;
        if (*option) start->argv[used++] = option;
        start->argv[used++] = start->resolved;
        start->envp = environment_for(envp, false, preload_entry, NULL);
    } else {
        // linker64 drops its own argv[0] and hands the file name to the program in that place.
        const bool renamed = count && strcmp(argv[0], start->resolved) != 0;
        if (renamed) snprintf(start->name, sizeof start->name, "VEXA_ARGV0=%s", argv[0]);
        start->path = LINKER;
        start->argv[used++] = (char *)LINKER;
        start->argv[used++] = start->resolved;
        start->envp = environment_for(envp, true, preload_entry, renamed ? start->name : NULL);
    }
    for (size_t i = 1; i < count; ++i) start->argv[used++] = argv[i];
    start->argv[used] = NULL;
    if (!start->envp) { free(start->argv); return -1; }
    trace("[VEXA][EXEC] pid=%d start %s\n", getpid(), start->resolved);
    return 0;
}

static void finish(struct start *start) {
    const int saved = errno;
    free(start->argv);
    free(start->envp);
    errno = saved;
}

EXPORT int execve(const char *path, char *const argv[], char *const envp[]) {
    struct start start;
    // posix_spawn's child comes through here again with what our posix_spawn prepared.
    if (path && !strcmp(path, LINKER)) return syscall(__NR_execve, path, argv, envp);
    if (prepare(&start, path, argv, envp)) return -1;
    syscall(__NR_execve, start.path, start.argv ? start.argv : argv, start.envp);
    trace("[VEXA][EXEC] %s failed: %s\n", path, strerror(errno));
    finish(&start);
    return -1;
}

EXPORT int execv(const char *path, char *const argv[]) {
    return execve(path, argv, environ);
}

static bool search_path(const char *name, char *found) {
    const char *directories = getenv("PATH");
    if (strchr(name, '/')) return snprintf(found, PATH_MAX, "%s", name) < PATH_MAX;
    if (!directories) directories = "/system/bin";
    while (*directories) {
        const size_t length = strcspn(directories, ":");
        if (length && snprintf(found, PATH_MAX, "%.*s/%s", (int)length, directories, name) < PATH_MAX &&
            !syscall(__NR_faccessat, AT_FDCWD, found, F_OK)) return true;
        directories += length + (directories[length] == ':');
    }
    errno = ENOENT;
    return false;
}

EXPORT int execvpe(const char *name, char *const argv[], char *const envp[]) {
    char path[PATH_MAX];
    return search_path(name, path) ? execve(path, argv, envp) : -1;
}

EXPORT int execvp(const char *name, char *const argv[]) {
    return execvpe(name, argv, environ);
}

EXPORT int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                       const posix_spawnattr_t *attributes, char *const argv[], char *const envp[]) {
    struct start start;
    if (prepare(&start, path, argv, envp ? envp : environ)) return errno;
    const int result = REAL(posix_spawn)(pid, start.path, actions, attributes,
                                         start.argv ? start.argv : argv, start.envp);
    finish(&start);
    return result;
}

EXPORT int posix_spawnp(pid_t *pid, const char *name, const posix_spawn_file_actions_t *actions,
                        const posix_spawnattr_t *attributes, char *const argv[], char *const envp[]) {
    char path[PATH_MAX];
    return search_path(name, path) ? posix_spawn(pid, path, actions, attributes, argv, envp) : errno;
}

// --- paths -------------------------------------------------------------------------------------

static bool is_self(const char *path) {
    if (!self_path[0] || !path || strncmp(path, "/proc/", 6)) return false;
    if (!strcmp(path, "/proc/self/exe")) return true;
    char own[32];
    snprintf(own, sizeof own, "/proc/%d/exe", getpid());
    return !strcmp(path, own);
}

static const char *translate(const char *path, char *buffer) {
    const size_t length = sizeof FOREIGN_PREFIX - 1;
    if (!path || !wine_root[0] || strncmp(path, FOREIGN_PREFIX, length) || (path[length] && path[length] != '/')) return path;
    return snprintf(buffer, PATH_MAX, "%s%s", wine_root, path + length) < PATH_MAX ? buffer : path;
}

static ssize_t self_link(char *buffer, size_t size) {
    const size_t length = strlen(self_path);
    const size_t copied = length < size ? length : size;
    memcpy(buffer, self_path, copied);
    return (ssize_t)copied;
}

EXPORT ssize_t readlink(const char *path, char *buffer, size_t size) {
    if (is_self(path)) return self_link(buffer, size);
    return syscall(__NR_readlinkat, AT_FDCWD, path, buffer, size);
}

EXPORT ssize_t readlinkat(int directory, const char *path, char *buffer, size_t size) {
    if (is_self(path)) return self_link(buffer, size);
    return syscall(__NR_readlinkat, directory, path, buffer, size);
}

EXPORT char *realpath(const char *path, char *resolved) {
    char buffer[PATH_MAX];
    return REAL(realpath)(is_self(path) ? self_path : translate(path, buffer), resolved);
}

static mode_t mode_argument(int flags, va_list args) {
    return flags & O_CREAT || (flags & O_TMPFILE) == O_TMPFILE ? (mode_t)va_arg(args, int) : 0;
}

EXPORT int open(const char *path, int flags, ...) {
    char buffer[PATH_MAX];
    va_list args;
    va_start(args, flags);
    const mode_t mode = mode_argument(flags, args);
    va_end(args);
    return syscall(__NR_openat, AT_FDCWD, translate(path, buffer), flags | O_LARGEFILE, mode);
}

EXPORT int openat(int directory, const char *path, int flags, ...) {
    char buffer[PATH_MAX];
    va_list args;
    va_start(args, flags);
    const mode_t mode = mode_argument(flags, args);
    va_end(args);
    return syscall(__NR_openat, directory, translate(path, buffer), flags | O_LARGEFILE, mode);
}

// What a fortified open() without a mode compiles to.
EXPORT int __open_2(const char *path, int flags) {
    char buffer[PATH_MAX];
    return syscall(__NR_openat, AT_FDCWD, translate(path, buffer), flags | O_LARGEFILE, 0);
}

EXPORT FILE *fopen(const char *path, const char *mode) {
    char buffer[PATH_MAX];
    return REAL(fopen)(translate(path, buffer), mode);
}

EXPORT int access(const char *path, int mode) {
    char buffer[PATH_MAX];
    return syscall(__NR_faccessat, AT_FDCWD, translate(path, buffer), mode);
}

EXPORT int stat(const char *path, struct stat *out) {
    char buffer[PATH_MAX];
    return REAL(stat)(translate(path, buffer), out);
}

EXPORT DIR *opendir(const char *path) {
    char buffer[PATH_MAX];
    return REAL(opendir)(translate(path, buffer));
}

EXPORT int connect(int fd, const struct sockaddr *address, socklen_t size) {
    const struct sockaddr_un *local = (const struct sockaddr_un *)address;
    const size_t start = offsetof(struct sockaddr_un, sun_path);
    if (address && size > start + 1 && address->sa_family == AF_UNIX && x11_socket[0]) {
        // The name may be abstract (leading zero) and need not be terminated.
        char name[sizeof local->sun_path + 1] = {0};
        const size_t skip = local->sun_path[0] ? 0 : 1;
        memcpy(name, local->sun_path + skip, size - start - skip);
        // X0.vexa next to ours takes the frames that go straight to Android (direct_present.h).
        if (strstr(name, "/.X11-unix/X") && strncmp(name, x11_socket, strlen(x11_socket))) {
            struct sockaddr_un ours = {.sun_family = AF_UNIX};
            memcpy(ours.sun_path, x11_socket, sizeof x11_socket);
            return syscall(__NR_connect, fd, &ours, sizeof ours);
        }
    }
    return syscall(__NR_connect, fd, address, size);
}

// --- executable memory -------------------------------------------------------------------------

// SELinux lets an app execute its own files and its own anonymous memory, but not file pages it has
// changed (execmod), which is what relocated DLL code is. Anonymous memory with the same content may.
static int replace_with_anonymous(void *address, size_t size, int protection) {
    const size_t page = (size_t)getpagesize();
    const uintptr_t start = (uintptr_t)address & ~(page - 1);
    const size_t length = (((uintptr_t)address + size + page - 1) & ~(page - 1)) - start;
    if (syscall(__NR_mprotect, start, length, PROT_READ)) return -1;
    char *copy = (char *)syscall(__NR_mmap, NULL, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (copy == MAP_FAILED) return -1;
    for (size_t offset = 0; offset < length;) {
        // Goes through the kernel so that a page past the end of the file reads as an error, not SIGBUS.
        struct iovec to = {copy + offset, length - offset}, from = {(char *)start + offset, length - offset};
        const ssize_t count = syscall(__NR_process_vm_readv, getpid(), &to, 1, &from, 1, 0);
        if (count > 0) { offset += (size_t)count; continue; }
        if (count < 0 && errno != EFAULT) { munmap(copy, length); return -1; }
        offset = (offset + page) & ~(page - 1);
    }
    if (syscall(__NR_mprotect, copy, length, protection) ||
        (void *)syscall(__NR_mremap, copy, length, length, MREMAP_MAYMOVE | MREMAP_FIXED, start) == MAP_FAILED) {
        const int saved = errno;
        munmap(copy, length);
        errno = saved;
        return -1;
    }
    __builtin___clear_cache((char *)start, (char *)start + length);
    return 0;
}

EXPORT int mprotect(void *address, size_t size, int protection) {
    if (!syscall(__NR_mprotect, address, size, protection)) return 0;
    if (errno != EACCES || !(protection & PROT_EXEC)) return -1;
    // Nor may the stack in use become executable (execstack). Wine asks for it when a program turns off data
    // execution prevention and all its memory becomes executable; no code ever runs from Wine's own stack.
    const uintptr_t stack = (uintptr_t)__builtin_frame_address(0);
    if (stack >= (uintptr_t)address && stack - (uintptr_t)address < size)
        return (int)syscall(__NR_mprotect, address, size, protection & ~PROT_EXEC);
    if (!replace_with_anonymous(address, size, protection)) {
        static atomic_bool reported;
        if (!atomic_exchange(&reported, true)) trace("[VEXA][EXEC] pid=%d changed file pages moved to anonymous memory\n", getpid());
        return 0;
    }
    errno = EACCES;
    return -1;
}

// --- system calls Android's filter kills --------------------------------------------------------

static struct sigaction program_sigsys;

static void on_sigsys(int signal, siginfo_t *info, void *context) {
    if (info->si_code == 1 /* SYS_SECCOMP */) {
        ((ucontext_t *)context)->uc_mcontext.regs[0] = (unsigned long)-ENOSYS;
        static _Atomic uint64_t seen[8];
        const unsigned number = (unsigned)info->si_syscall & 511;
        const uint64_t bit = 1ull << (number & 63);
        if (!(atomic_fetch_or(&seen[number >> 6], bit) & bit)) trace("[VEXA][EXEC] pid=%d system call %u is not allowed here\n", getpid(), number);
        return;
    }
    if (program_sigsys.sa_flags & SA_SIGINFO) program_sigsys.sa_sigaction(signal, info, context);
    else if (program_sigsys.sa_handler != SIG_DFL && program_sigsys.sa_handler != SIG_IGN) program_sigsys.sa_handler(signal);
}

EXPORT int sigaction(int signal, const struct sigaction *action, struct sigaction *previous) {
    if (signal != SIGSYS) return REAL(sigaction)(signal, action, previous);
    if (previous) *previous = program_sigsys;
    if (action) program_sigsys = *action;
    return 0;
}

__attribute__((constructor)) static void initialise(int argc, char **argv, char **envp) {
    (void)envp;
    const char *value = getenv("VEXA_EXEC_TRACE");
    tracing = value && *value == '1';
    if ((value = getenv("VEXA_WINE_ROOT"))) snprintf(wine_root, sizeof wine_root, "%s", value);
    if ((value = getenv("VEXA_X11_SOCKET")) && strlen(value) < sizeof x11_socket) strcpy(x11_socket, value);
    if ((value = getenv("LD_PRELOAD"))) snprintf(preload, sizeof preload, "%s", value);

    char link[PATH_MAX] = {0};
    syscall(__NR_readlinkat, AT_FDCWD, "/proc/self/exe", link, sizeof link - 1);
    if (strstr(link, "/linker64") && argc > 0) {
        if (!REAL(realpath)(argv[0], self_path)) self_path[0] = 0;
    } else {
        snprintf(self_path, sizeof self_path, "%s", link);
    }
    if ((value = getenv("VEXA_ARGV0"))) {
        if (argc > 0 && (argv[0] = strdup(value)) == NULL) _exit(127);
        unsetenv("VEXA_ARGV0");
    }
    trace("[VEXA][EXEC] pid=%d is %s (%s, argv0 %s)\n", getpid(), self_path, link, argc > 0 ? argv[0] : "-");
    const char *name = strrchr(self_path, '/');
    if (name) prctl(PR_SET_NAME, name + 1);

    struct sigaction action = {.sa_sigaction = on_sigsys, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART | SA_NODEFER};
    REAL(sigaction)(SIGSYS, &action, &program_sigsys);
}
