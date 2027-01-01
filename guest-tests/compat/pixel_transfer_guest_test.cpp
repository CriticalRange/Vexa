#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <type_traits>
#include "../../third_party/FEX/ThunkLibs/libGL/pixel_transfer_state.h"
using GLenum = unsigned;
using GLfloat = float;
using GLint = int;
using GLsizei = int;
using GLuint = unsigned;
using GLushort = unsigned short;
constexpr unsigned GL_INVALID_OPERATION=0x0502, GL_INVALID_ENUM=0x0500, GL_INVALID_VALUE=0x0501;
#define VEXA_GL_GUEST_EXPORT extern "C"
static vexa_pixel::PixelTransferState state;
static unsigned error;
static bool compiling, inside;
static std::function<void()> recorded;
static vexa_pixel::PixelTransferState& VexaPixelState() { return state; }
static void fexfn_pack_VEXA_CompatError(unsigned value) { error=value; }
static bool VexaPixelInsideBegin() { return inside; }
static bool VexaPixelRecord(std::function<void()> callback) { if (!compiling) return false; recorded=std::move(callback); return true; }
static bool VexaPixelMapRead(const void* source, void* dest, size_t bytes) { if (!source) return false; std::memcpy(dest,source,bytes); return true; }
#include "../../third_party/FEX/ThunkLibs/libGL/pixel_transfer_guest.inc"
int main() {
  glPixelTransferf(0x0D14, 2.5f);
  assert(state.scale[0] == 2.5f);
  compiling=true; glPixelZoom(2, -3); assert(state.zoom_x == 1);
  compiling=false; recorded(); assert(state.zoom_x == 2 && state.zoom_y == -3);
  GLushort table[] = {0, 65535};
  glPixelMapusv(0x0C76, 2, table);
  assert(state.maps[6].size() == 2 && state.maps[6][0] == 0 && state.maps[6][1] == 1);
  GLushort result[2]{}; glGetPixelMapusv(0x0C76, result); assert(result[0] == 0 && result[1] == 65535);
  glPixelMapusv(0x0C70, 3, table); assert(error == GL_INVALID_VALUE);
  error=0; inside=true; glPixelTransferi(0x0D10, 1); assert(error == GL_INVALID_OPERATION && !state.map_color);
  double value; unsigned count; assert(VexaPixelQuery(0x0CB6,&value,count) && value == 2 && count == 1);
  puts("pixel transfer guest adapter OK");
}
