// Sending and receiving the records of protocol.h. Plain C, shared like protocol.h.
#pragma once
#include "protocol.h"

#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static inline struct vexa_wire vexa_wire_make(uint32_t type, uint64_t id) {
    struct vexa_wire m;
    memset(&m, 0, sizeof m);
    m.magic = VEXA_WIRE_MAGIC;
    m.type = type;
    m.id = id;
    return m;
}

static inline int vexa_wire_write(int fd, const void *data, size_t size) {
    const char *at = (const char *)data;
    while (size) {
        const ssize_t done = send(fd, at, size, MSG_NOSIGNAL);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return 0;
        at += done;
        size -= (size_t)done;
    }
    return 1;
}

// A sender with a payload needs a lock around this, as do several senders on one socket.
static inline int vexa_wire_send(int fd, struct vexa_wire *m, const void *payload, uint32_t size) {
    m->payload = size;
    return vexa_wire_write(fd, m, sizeof *m) && (!size || vexa_wire_write(fd, payload, size));
}

static inline int vexa_wire_read(int fd, void *data, size_t size) {
    char *at = (char *)data;
    while (size) {
        const ssize_t done = recv(fd, at, size, 0);
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) return 0;
        at += done;
        size -= (size_t)done;
    }
    return 1;
}

// False for a closed connection as well as for a record nobody may send.
static inline int vexa_wire_receive(int fd, struct vexa_wire *m) { return vexa_wire_read(fd, m, sizeof *m) && vexa_wire_valid(m); }

static inline int vexa_wire_wait(int fd, int milliseconds) {
    struct pollfd watched;
    int ready;
    watched.fd = fd;
    watched.events = POLLIN;
    watched.revents = 0;
    do ready = poll(&watched, 1, milliseconds); while (ready < 0 && errno == EINTR);
    return ready > 0;
}

static inline void vexa_wire_limit(int fd, int option, int milliseconds) {
    struct timeval limit;
    limit.tv_sec = milliseconds / 1000;
    limit.tv_usec = milliseconds % 1000 * 1000;
    setsockopt(fd, SOL_SOCKET, option, &limit, sizeof limit);
}

// Connects and says Hello; -1 if the app is not there. Sending never blocks a game for long.
static inline int vexa_wire_connect(const char *path, int role, uint64_t id) {
    struct sockaddr_un address;
    struct vexa_wire hello = vexa_wire_make(VEXA_HELLO, id);
    int fd;
    if (!path || !*path || strlen(path) >= sizeof address.sun_path) return -1;
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    if ((fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0) return -1;
    vexa_wire_limit(fd, SO_SNDTIMEO, 1000);
    hello.hello.role = role;
    hello.hello.pid = getpid();
    if (connect(fd, (struct sockaddr *)&address, sizeof address) || !vexa_wire_send(fd, &hello, NULL, 0)) {
        close(fd);
        return -1;
    }
    return fd;
}
