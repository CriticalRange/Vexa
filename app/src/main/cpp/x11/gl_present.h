#pragma once
#include <cstdint>

namespace Vexa::X11 {
/// From here on a drawable's number means a pbuffer, which has a size and is never shown. X's own
/// numbers use 29 bits.
constexpr uint32_t kGlPbuffer = 0x80000000;
uint32_t AddGlPbuffer(uint32_t width, uint32_t height);
}
