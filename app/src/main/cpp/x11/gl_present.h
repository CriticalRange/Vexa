#pragma once
#include <cstdint>

namespace Vexa::X11 {
/// From here on a drawable's number means a pbuffer, which has a size and is never shown. X's own
/// numbers use 29 bits.
constexpr uint32_t kGlPbuffer = 0x80000000;
uint32_t AddGlPbuffer(uint32_t width, uint32_t height);
/// From here up to the pbuffers it means a surface of Wine's driver without the X server (winedrv/protocol.h),
/// whose own number needs 64 bits and whose size only the driver knows.
constexpr uint32_t kGlDriver = 0x40000000;
uint32_t GlDriverWindow(uint64_t surface);
void SetGlDriverSize(uint64_t surface, uint32_t width, uint32_t height);
}
