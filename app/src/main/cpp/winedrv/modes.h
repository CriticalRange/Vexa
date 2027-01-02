// The display modes Windows programs can choose from. Plain C, shared like protocol.h.
#pragma once
#include "protocol.h"

struct vexa_mode { int width, height, rate; };
#define VEXA_MAX_MODES 32

// Ordinary PC sizes at 60 Hz and at the panel's rate. The phone scales whichever is chosen to its
// screen, so the list need not fit the panel. The current mode is always in it. Returns the count.
static inline int vexa_mode_list(struct vexa_mode current, int panel_rate, struct vexa_mode out[VEXA_MAX_MODES]) {
    static const short sizes[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1280, 1024}, {1366, 768},
                                     {1600, 900}, {1600, 720}, {1920, 1080}, {2400, 1080}, {2560, 1440}};
    int count = 0, known = 0;
    unsigned i, r;
    for (i = 0; i < sizeof sizes / sizeof *sizes; ++i)
        for (r = 0; r < (panel_rate > 60 ? 2u : 1u); ++r) {
            struct vexa_mode mode;
            mode.width = sizes[i][0];
            mode.height = sizes[i][1];
            mode.rate = r ? panel_rate : 60;
            known |= mode.width == current.width && mode.height == current.height && mode.rate == current.rate;
            out[count++] = mode;
        }
    if (!known) out[count++] = current;
    return count;
}
