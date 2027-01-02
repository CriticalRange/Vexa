// What winevexa.drv, the Vulkan library and the app say to each other, over local stream sockets.
//
// A Wine process has one control connection: windows, cursor, modes and clipboard go to the app, input
// comes back. Pixels have a connection for every surface, because receiving an AHardwareBuffer may
// swallow whatever was sent right behind it: after Buffer the sender waits for Ready.
//
// Everything is a fixed-size record; only the types that say so are followed by `payload` bytes.
// Plain C: Wine builds a copy of this file (dlls/winevexa.drv), which has to stay identical.
#pragma once
#include <stdint.h>

#define VEXA_WIRE_MAGIC 0x31445756u // "VWD1"; counts up when a record changes its meaning
#define VEXA_WIRE_MAX_PAYLOAD (1u << 20)
#define VEXA_WIRE_MAX_BUFFERS 8
#define VEXA_WIRE_MAX_SIZE 16384 // of a buffer or a mode, in pixels

enum vexa_wire_type {
    // Either way
    VEXA_HELLO = 1, // `id`: what the connection is for, see enum vexa_wire_role; the app answers Hello with the mode
    VEXA_MODE,      // size and refresh rate of the Windows screen; the app tells every process about a change
    VEXA_CLIPBOARD, // payload: UTF-8 text

    // To the app, control
    VEXA_WINDOW = 16,     // `id`: window handle; place on the screen and visibility of a top-level window
    VEXA_WINDOW_GONE,     // `id`: window handle
    VEXA_ORDER,           // payload: 32-bit handles from top to bottom; `id`: when it was true, CLOCK_MONOTONIC
    VEXA_SURFACE,         // `id`: surface; a game's picture inside a window, relative to the window
    VEXA_SURFACE_GONE,    // `id`: surface
    VEXA_CURSOR_IMAGE,    // `id`: cursor; payload: premultiplied RGBA pixels
    VEXA_CURSOR_GONE,     // `id`: cursor
    VEXA_CURSOR,          // `id`: cursor to show, 0 for none; x and y say where Windows has it
    VEXA_CURSOR_POSITION, // the game moved it
    VEXA_CLIP,            // keep the cursor inside, or not
    VEXA_CLIPBOARD_OWNER, // this process wants the phone's clipboard text

    // To the app, pixels
    VEXA_BUFFER = 32, // an AHardwareBuffer's handle follows, then the app replies Ready
    VEXA_PRESENT,     // show the buffer `buffer.index`

    // To Wine, control
    VEXA_MOTION = 48,
    VEXA_BUTTON,
    VEXA_WHEEL,
    VEXA_KEY,
    VEXA_TEXT, // `id`: one UTF-16 unit that no key produces

    // To Wine, pixels
    VEXA_READY = 64,
    VEXA_RELEASE, // the buffer is no longer read, if it was not presented again since `serial`
};

enum vexa_wire_role { VEXA_ROLE_CONTROL = 1, VEXA_ROLE_WINDOW, VEXA_ROLE_SURFACE }; // what a Hello's id is

enum vexa_wire_flags {
    VEXA_VISIBLE = 1,
    VEXA_OPAQUE = 2, // ignore the alpha channel
    VEXA_TURNED = 4, // by a quarter, see x11/quarter_turn.h: the buffer is as wide as the picture is high
};

struct vexa_wire {
    uint32_t magic;
    uint32_t type;
    uint64_t id;
    union {
        struct { int32_t role, pid; } hello;
        struct { int32_t width, height, rate; } mode;                  // rate in Hz
        struct { int32_t x, y, width, height; uint32_t flags; } window;
        struct { int32_t x, y, width, height; uint32_t flags, window; } surface;
        struct { int32_t width, height, hot_x, hot_y; } image;
        struct { int32_t x, y; } cursor;
        struct { int32_t left, top, right, bottom; uint32_t active; } clip;
        struct { uint32_t index, flags; int32_t width, height; } buffer; // width and height: of the picture
        struct { int32_t x, y, dx, dy; uint32_t relative; } motion;
        struct { int32_t button; uint32_t down; } button;               // 1 left, 2 middle, 3 right, 4 and 5 the side ones
        struct { int32_t delta; uint32_t horizontal; } wheel;           // 120 is one notch
        struct { uint32_t scan, down; } key;                            // PC scan code, +0x100 with an E0 and +0x200 with an E1 prefix
        int32_t raw[10];
    };
    uint32_t serial;
    uint32_t payload;
};
#ifdef __cplusplus
static_assert(sizeof(struct vexa_wire) == 64, "the record's size is part of the protocol");
#else
_Static_assert(sizeof(struct vexa_wire) == 64, "the record's size is part of the protocol");
#endif

static inline int vexa_wire_has_payload(uint32_t type) {
    return type == VEXA_CLIPBOARD || type == VEXA_ORDER || type == VEXA_CURSOR_IMAGE;
}

static inline int vexa_wire_sane_size(int32_t width, int32_t height) {
    return width > 0 && height > 0 && width <= VEXA_WIRE_MAX_SIZE && height <= VEXA_WIRE_MAX_SIZE;
}

// Whether a record that arrived can be used at all. Its handles and ids may still be unknown.
static inline int vexa_wire_valid(const struct vexa_wire *m) {
    if (m->magic != VEXA_WIRE_MAGIC || m->payload > VEXA_WIRE_MAX_PAYLOAD) return 0;
    if (m->payload && !vexa_wire_has_payload(m->type)) return 0;
    switch (m->type) {
    case VEXA_MODE: return vexa_wire_sane_size(m->mode.width, m->mode.height) && m->mode.rate > 0;
    case VEXA_ORDER: return m->payload % 4 == 0;
    case VEXA_CURSOR_IMAGE:
        return m->image.width > 0 && m->image.height > 0 && m->image.width <= 512 && m->image.height <= 512 &&
               m->payload == 4u * (uint32_t)m->image.width * (uint32_t)m->image.height;
    case VEXA_BUFFER: case VEXA_PRESENT:
        return m->buffer.index < VEXA_WIRE_MAX_BUFFERS && vexa_wire_sane_size(m->buffer.width, m->buffer.height);
    case VEXA_READY: case VEXA_RELEASE: return m->buffer.index < VEXA_WIRE_MAX_BUFFERS;
    default: return 1;
    }
}
