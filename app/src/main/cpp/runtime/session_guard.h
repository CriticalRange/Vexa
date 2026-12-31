#pragma once

/* The guard stays native: no JVM, FEX, guest libraries or guest credentials.
 * Only the worker owns its CLOEXEC socket endpoint. Worker death (including
 * SIGKILL) therefore closes the channel even if Wine daemonizes/reparents.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static inline int vexa_valid_session_token(const char *token) {
    return token && strlen(token) == 32 && strspn(token, "0123456789abcdef") == 32;
}

static inline unsigned vexa_signal_session_members(const char *token, int sig) {
    if (!vexa_valid_session_token(token)) return 0;
    char expected[64];
    snprintf(expected, sizeof(expected), "VEXA_COMPAT_SESSION=%s", token);
    DIR *proc = opendir("/proc");
    if (!proc) return 0;
    unsigned signalled = 0;
    struct dirent *entry;
    while ((entry = readdir(proc))) {
        if (!entry->d_name[0] || strspn(entry->d_name, "0123456789") != strlen(entry->d_name)) continue;
        const pid_t pid = (pid_t)strtol(entry->d_name, NULL, 10);
        if (pid <= 1 || pid == getpid()) continue;
        char path[64];
        snprintf(path, sizeof(path), "/proc/%d", pid);
        struct stat st;
        if (stat(path, &st) || st.st_uid != getuid()) continue;
        snprintf(path, sizeof(path), "/proc/%d/environ", pid);
        FILE *input = fopen(path, "re");
        if (!input) continue;
        char *item = NULL;
        size_t capacity = 0;
        ssize_t length;
        while ((length = getdelim(&item, &capacity, '\0', input)) > 0) {
            if (((size_t)length == strlen(expected) || (size_t)length == strlen(expected) + 1) &&
                !strcmp(item, expected)) {
                if (!kill(pid, sig)) ++signalled;
                break;
            }
        }
        free(item);
        fclose(input);
    }
    closedir(proc);
    return signalled;
}

static inline int vexa_watch_session(int fd, const char *token) {
    if (!vexa_valid_session_token(token)) return 126;
    const char ready = 'R';
    if (send(fd, &ready, 1, MSG_NOSIGNAL) != 1) {
        /* The owner can die before the startup acknowledgement. */
        vexa_signal_session_members(token, SIGKILL);
        return 0;
    }
    char ignored[16];
    ssize_t count;
    do { count = read(fd, ignored, sizeof(ignored)); }
    while (count > 0 || (count < 0 && errno == EINTR));
    close(fd);
    /* Catch children that were already forking when their parent was killed.
     * Exact random tag + same UID also handles setsid() / double-fork helpers.
     */
    for (unsigned pass = 0; pass < 3; ++pass) {
        vexa_signal_session_members(token, SIGKILL);
        if (pass != 2) usleep(100000);
    }
    return 0;
}

struct VexaSessionGuard { pid_t pid; int fd; };

static inline void vexa_close_session_guard(struct VexaSessionGuard *guard) {
    if (!guard) return;
    if (guard->fd >= 0) close(guard->fd);
    guard->fd = -1;
    if (guard->pid > 0) {
        while (waitpid(guard->pid, NULL, 0) < 0 && errno == EINTR) {}
    }
    guard->pid = -1;
}

/* Returns an errno value; never launch an unguarded compatibility session. */
static inline int vexa_start_session_guard(const char *loader, const char *token,
                                           struct VexaSessionGuard *guard) {
    if (!guard) return EINVAL;
    guard->pid = -1;
    guard->fd = -1;
    if (!loader || !loader[0] || !vexa_valid_session_token(token)) return EINVAL;
    int channel[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, channel)) return errno;
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error) { close(channel[0]); close(channel[1]); return error; }
    error = posix_spawn_file_actions_adddup2(&actions, channel[1], STDIN_FILENO);
    if (!error && channel[0] != STDIN_FILENO) error = posix_spawn_file_actions_addclose(&actions, channel[0]);
    if (!error && channel[1] != STDIN_FILENO) error = posix_spawn_file_actions_addclose(&actions, channel[1]);
    posix_spawnattr_t attr;
    const int attrError = posix_spawnattr_init(&attr);
    if (!error) error = attrError;
    if (!error) error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    if (!error) error = posix_spawnattr_setpgroup(&attr, 0);
    char *args[] = {(char *)loader, (char *)"--vexa-watch-session", (char *)token, NULL};
    char *env[] = {(char *)"PATH=/system/bin", NULL};
    if (!error) error = posix_spawn(&guard->pid, loader, &actions, &attr, args, env);
    if (!attrError) posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    close(channel[1]);
    if (error) { close(channel[0]); guard->pid = -1; return error; }
    guard->fd = channel[0];
    struct pollfd pollfd = {guard->fd, POLLIN, 0};
    int result;
    do { result = poll(&pollfd, 1, 2000); } while (result < 0 && errno == EINTR);
    char ready = 0;
    ssize_t count = -1;
    if (result > 0 && (pollfd.revents & POLLIN)) {
        do { count = read(guard->fd, &ready, 1); } while (count < 0 && errno == EINTR);
    }
    if (count != 1 || ready != 'R') {
        vexa_close_session_guard(guard);
        return EIO;
    }
    return 0;
}
