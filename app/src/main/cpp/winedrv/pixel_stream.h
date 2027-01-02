// The sending end of one surface's pixels: hands buffers to the app once, then presents them by number.
// Plain C, shared like protocol.h. Not thread-safe.
#pragma once
#include "wire_io.h"

#include <android/hardware_buffer.h>

struct vexa_stream {
    int fd; // -1: the app is gone; presenting fails from then on
    struct {
        uint32_t serial;
        int shown; // the app may still read it
    } buffers[VEXA_WIRE_MAX_BUFFERS];
    uint32_t serial;
};

static inline void vexa_stream_close(struct vexa_stream *s) {
    if (s->fd >= 0) close(s->fd);
    s->fd = -1;
}

static inline int vexa_stream_open(struct vexa_stream *s, const char *path, int role, uint64_t id) {
    memset(s, 0, sizeof *s);
    s->fd = vexa_wire_connect(path, role, id);
    if (s->fd >= 0) vexa_wire_limit(s->fd, SO_RCVTIMEO, 1000);
    return s->fd >= 0;
}

static inline void vexa_stream_take(struct vexa_stream *s, const struct vexa_wire *m) {
    const uint32_t index = m->buffer.index;
    if (m->type == VEXA_RELEASE && s->buffers[index].serial == m->serial) s->buffers[index].shown = 0;
}

// Takes in what was released, waiting at most `milliseconds` for the first. False when the app is gone.
static inline int vexa_stream_poll(struct vexa_stream *s, int milliseconds) {
    struct vexa_wire m;
    if (s->fd < 0) return 0;
    while (vexa_wire_wait(s->fd, milliseconds)) {
        if (!vexa_wire_receive(s->fd, &m)) {
            vexa_stream_close(s);
            return 0;
        }
        vexa_stream_take(s, &m);
        milliseconds = 0;
    }
    return 1;
}

// `width` and `height` are the picture's, before it was turned.
static inline int vexa_stream_add(struct vexa_stream *s, uint32_t index, const AHardwareBuffer *buffer, int width, int height, uint32_t flags) {
    struct vexa_wire m = vexa_wire_make(VEXA_BUFFER, 0);
    m.buffer.index = index;
    m.buffer.flags = flags;
    m.buffer.width = width;
    m.buffer.height = height;
    if (s->fd < 0) return 0;
    if (vexa_wire_send(s->fd, &m, NULL, 0) && !AHardwareBuffer_sendHandleToUnixSocket(buffer, s->fd))
        while (vexa_wire_receive(s->fd, &m)) {
            if (m.type == VEXA_READY) return 1;
            vexa_stream_take(s, &m);
        }
    vexa_stream_close(s);
    return 0;
}

static inline int vexa_stream_present(struct vexa_stream *s, uint32_t index, int width, int height, uint32_t flags) {
    struct vexa_wire m = vexa_wire_make(VEXA_PRESENT, 0);
    if (s->fd < 0) return 0;
    m.buffer.index = index;
    m.buffer.flags = flags;
    m.buffer.width = width;
    m.buffer.height = height;
    m.serial = ++s->serial;
    if (!vexa_wire_send(s->fd, &m, NULL, 0)) {
        vexa_stream_close(s);
        return 0;
    }
    s->buffers[index].serial = m.serial;
    s->buffers[index].shown = 1;
    return 1;
}
