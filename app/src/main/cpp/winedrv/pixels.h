// Window contents from GDI's BGRX into the RGBA Android can compose. Plain C, shared like protocol.h.
#pragma once
#include <stdint.h>

#define VEXA_NO_KEY 0xffffffffu

struct vexa_blend {
    uint32_t alpha_mask; // not 0: the source has premultiplied alpha
    uint32_t alpha;      // 0 to 255 for the whole window
    uint32_t key;        // a color (0x00RRGGBB) that is not there, or VEXA_NO_KEY
};

static inline int vexa_blend_opaque(const struct vexa_blend *b) { return !b->alpha_mask && b->alpha == 255 && b->key == VEXA_NO_KEY; }

static inline uint32_t vexa_swizzle(uint32_t bgra) { return (bgra & 0xff00ff00u) | (bgra >> 16 & 0xffu) | (bgra & 0xffu) << 16; }

static inline uint32_t vexa_scale_pixel(uint32_t pixel, uint32_t alpha) {
    const uint32_t even = (pixel & 0x00ff00ffu) * alpha + 0x00800080u, odd = (pixel >> 8 & 0x00ff00ffu) * alpha + 0x00800080u;
    return ((even + (even >> 8 & 0x00ff00ffu)) >> 8 & 0x00ff00ffu) | ((odd + (odd >> 8 & 0x00ff00ffu)) & 0xff00ff00u);
}

static inline uint32_t vexa_blend_pixel(uint32_t bgrx, const struct vexa_blend *b) {
    if (b->key != VEXA_NO_KEY && (bgrx & 0xffffffu) == b->key) return 0;
    if (!b->alpha_mask) bgrx |= 0xff000000u;
    bgrx = vexa_swizzle(bgrx);
    return b->alpha == 255 ? bgrx : vexa_scale_pixel(bgrx, b->alpha);
}

// Converts one rectangle; the strides are in pixels. `shape` is null or a 1 bit per pixel mask, most
// significant bit first, of `shape_stride` bytes a row.
static inline void vexa_convert(uint32_t *to, int to_stride, const uint32_t *from, int from_stride, int left, int top, int right, int bottom,
                                const struct vexa_blend *blend, const uint8_t *shape, int shape_stride) {
    const int opaque = vexa_blend_opaque(blend);
    int x, y;
    for (y = top; y < bottom; ++y) {
        uint32_t *out = to + (intptr_t)y * to_stride;
        const uint32_t *in = from + (intptr_t)y * from_stride;
        if (opaque) for (x = left; x < right; ++x) out[x] = vexa_swizzle(in[x]) | 0xff000000u;
        else for (x = left; x < right; ++x) out[x] = vexa_blend_pixel(in[x], blend);
        if (shape) {
            const uint8_t *row = shape + (intptr_t)y * shape_stride;
            for (x = left; x < right; ++x) if (!(row[x >> 3] & 0x80 >> (x & 7))) out[x] = 0;
        }
    }
}
