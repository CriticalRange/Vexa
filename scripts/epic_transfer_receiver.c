#define _GNU_SOURCE
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <unistd.h>

/* One authenticated local ADB-forward stream, confined to one Epic game root.
 * Crypto uses Android's accelerated platform implementation in this standalone
 * diagnostic executable; it is not a dependency of the shipped application. */
static void *(*ctx_new)(void);
static void (*ctx_free)(void *);
static const void *(*sha1)(void);
static int (*digest_init)(void *, const void *, void *);
static int (*digest_update)(void *, const void *, size_t);
static int (*digest_final)(void *, unsigned char *, unsigned *);
static unsigned char buffer[1024 * 1024];
static char partial_name[64];

static int crypto_init(void) {
    void *lib = dlopen("libcrypto.so", RTLD_NOW);
    if (!lib) return -1;
    ctx_new = dlsym(lib, "EVP_MD_CTX_new");
    ctx_free = dlsym(lib, "EVP_MD_CTX_free");
    sha1 = dlsym(lib, "EVP_sha1");
    digest_init = dlsym(lib, "EVP_DigestInit_ex");
    digest_update = dlsym(lib, "EVP_DigestUpdate");
    digest_final = dlsym(lib, "EVP_DigestFinal_ex");
    return ctx_new && ctx_free && sha1 && digest_init && digest_update && digest_final ? 0 : -1;
}

static int line(int fd, char *out, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t got = read(fd, &c, 1);
        if (got < 0 && errno == EINTR) continue;
        if (got != 1 || c == '\0') return -1;
        if (c == '\n') { out[n] = 0; return 0; }
        out[n++] = c;
    }
    return -1;
}

static int putall(int fd, const void *data, size_t size) {
    const unsigned char *p = data;
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n; size -= (size_t)n;
    }
    return 0;
}

static int finish_hash(void *ctx, char result[41]) {
    unsigned char bytes[64]; unsigned n = 0;
    if (!digest_final(ctx, bytes, &n) || n != 20) return -1;
    for (unsigned i = 0; i < n; i++) sprintf(result + 2 * i, "%02x", bytes[i]);
    result[40] = 0;
    return 0;
}

static int hash_file(int fd, char result[41]) {
    void *ctx = ctx_new();
    if (!ctx || !digest_init(ctx, sha1(), NULL)) { if (ctx) ctx_free(ctx); return -1; }
    int ok = 0;
    for (;;) {
        ssize_t n = read(fd, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = -1; break; }
        if (!n) break;
        if (!digest_update(ctx, buffer, (size_t)n)) { ok = -1; break; }
    }
    if (!ok) ok = finish_hash(ctx, result);
    ctx_free(ctx);
    return ok;
}

static int parent_of(int root, const char *path, char base[NAME_MAX + 1]) {
    size_t len = strlen(path);
    if (!len || *path == '/' || path[len - 1] == '/' || len >= 4000 || strstr(path, "//")) return -1;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++)
        if (*p < 32 || *p == '\\') return -1;
    char copy[4096]; strcpy(copy, path);
    int dir = dup(root);
    if (dir < 0) return -1;
    char *state = NULL, *part = strtok_r(copy, "/", &state);
    int first = 1;
    while (part) {
        char *next = strtok_r(NULL, "/", &state);
        if (!strcmp(part, ".") || !strcmp(part, "..") || strlen(part) > NAME_MAX ||
            !strncmp(part, ".vexa-socket-partial", 20) ||
            (first && (!strcmp(part, ".egstore") || !strcmp(part, ".vexa-transfer-partial")))) { close(dir); return -1; }
        first = 0;
        if (!next) { strcpy(base, part); return dir; }
        int child = openat(dir, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (child < 0 && errno == ENOENT) {
            if (mkdirat(dir, part, 0700) && errno != EEXIST) { close(dir); return -1; }
            child = openat(dir, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        }
        close(dir);
        if (child < 0) return -1;
        dir = child; part = next;
    }
    close(dir); return -1;
}

static int transfer(int client, int root, const char *header) {
    char count[32], expected[41], path[4096], base[NAME_MAX + 1];
    int offset = 0;
    if (sscanf(header, "PUT %31s %40s %n", count, expected, &offset) != 2 || !offset) return -1;
    const char *name = header + offset;
    if (strlen(name) >= sizeof(path)) return -1;
    strcpy(path, name);
    for (const char *p = count; *p; p++) if (!isdigit((unsigned char)*p)) return -1;
    errno = 0; char *end = NULL;
    uint64_t size = strtoull(count, &end, 10);
    if (errno || !end || *end || size > 16ULL * 1024 * 1024 * 1024 || strlen(expected) != 40) return -1;
    for (const char *p = expected; *p; p++) if (!strchr("0123456789abcdef", *p)) return -1;
    int dir = parent_of(root, path, base);
    if (dir < 0) return -1;
    int old = openat(dir, base, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (old >= 0) {
        struct stat st; char actual[41];
        int have = !fstat(old, &st) && S_ISREG(st.st_mode) && (uint64_t)st.st_size == size &&
                   !hash_file(old, actual) && !strcmp(actual, expected);
        close(old);
        if (have) { close(dir); return putall(client, "HAVE\n", 5); }
    }
    struct statvfs space;
    if (fstatvfs(root, &space) || (uint64_t)space.f_bavail * space.f_frsize < size + 8ULL * 1024 * 1024 * 1024) {
        close(dir); return -1;
    }
    int file = openat(root, partial_name, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    void *ctx = ctx_new();
    if (file < 0 || !ctx || !digest_init(ctx, sha1(), NULL)) {
        if (file >= 0) close(file); if (ctx) ctx_free(ctx); close(dir); return -1;
    }
    int ok = putall(client, "SEND\n", 5);
    uint64_t remaining = size;
    while (!ok && remaining) {
        size_t want = remaining < sizeof(buffer) ? (size_t)remaining : sizeof(buffer);
        ssize_t n = read(client, buffer, want);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || putall(file, buffer, (size_t)n) || !digest_update(ctx, buffer, (size_t)n)) { ok = -1; break; }
        remaining -= (uint64_t)n;
    }
    char actual[41];
    if (!ok && (finish_hash(ctx, actual) || strcmp(actual, expected))) ok = -1;
    ctx_free(ctx);
    if (!ok && (fchmod(file, 0644) || fsync(file))) ok = -1;
    close(file);
    if (!ok && renameat(root, partial_name, dir, base)) ok = -1;
    if (!ok && fsync(dir)) ok = -1;
    close(dir);
    if (ok) { unlinkat(root, partial_name, 0); return -1; }
    return putall(client, "OK\n", 3);
}

int main(int argc, char **argv) {
    snprintf(partial_name, sizeof(partial_name), ".vexa-socket-partial-%ld", (long)getpid());
    if (argc != 4 || strlen(argv[1]) > 90 || strlen(argv[2]) != 64 || crypto_init()) return 2;
    const char *prefix = "/data/user/0/com.critical.vexaemulator/files/guests/epic-";
    char resolved[PATH_MAX];
    if (!realpath(argv[3], resolved) || strncmp(resolved, prefix, strlen(prefix)) ||
        strlen(resolved + strlen(prefix)) != 32) return 3;
    for (const char *p = resolved + strlen(prefix); *p; p++) if (!strchr("0123456789abcdef", *p)) return 3;
    int root = open(resolved, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (root < 0 || listener < 0) return 4;
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    memcpy(address.sun_path + 1, argv[1], strlen(argv[1]));
    socklen_t length = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(argv[1]));
    if (bind(listener, (void *)&address, length) || listen(listener, 2)) return 5;
    signal(SIGPIPE, SIG_IGN);
    puts("READY"); fflush(stdout);
    int done = 0;
    while (!done) {
        struct pollfd event = {.fd = listener, .events = POLLIN};
        if (poll(&event, 1, 300000) <= 0) break;
        int client = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
        if (client < 0) continue;
        struct ucred peer; socklen_t peer_len = sizeof(peer);
        if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &peer_len) ||
            (peer.uid != 0 && peer.uid != 2000 && peer.uid != getuid())) { close(client); continue; }
        struct timeval timeout = {.tv_sec = 120};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        char request[4096];
        if (line(client, request, sizeof(request)) || strncmp(request, "AUTH ", 5) || strlen(request + 5) != 64) {
            close(client); continue;
        }
        unsigned difference = 0;
        for (unsigned i = 0; i < 64; i++) difference |= (unsigned char)request[5+i] ^ (unsigned char)argv[2][i];
        if (difference || putall(client, "READY\n", 6)) { close(client); continue; }
        while (!line(client, request, sizeof(request))) {
            if (!strcmp(request, "DONE")) { putall(client, "BYE\n", 4); done = 1; break; }
            if (transfer(client, root, request)) { putall(client, "ERROR\n", 6); break; }
        }
        close(client);
        unlinkat(root, partial_name, 0);
    }
    close(listener); close(root);
    return done ? 0 : 6;
}
