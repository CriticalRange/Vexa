#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/pixel_unpack_core.h"

using namespace vexa_pixel;
static bool near(float a, float b) { return std::abs(a - b) < 1e-6f; }
int main() {
  Unpack unpack; Transfer transfer; std::vector<float> result;
  const std::uint8_t rgb[] = {255,0,0, 0,255,0, 0,0, 0,0,255, 255,255,255, 0,0};
  assert(rgba32f(rgb, sizeof(rgb), 2, 2, Format::RGB, Type::U8, unpack, transfer, result));
  assert(result.size() == 16 && near(result[0], 1) && near(result[1], 0));
  assert(near(result[8], 0) && near(result[10], 1) && near(result[15], 1));
  auto old = result;
  assert(!rgba32f(rgb, sizeof(rgb) - 3, 2, 2, Format::RGB, Type::U8, unpack, transfer, result));
  assert(result == old);
  unpack.row_length = 2; unpack.skip_rows = 1; unpack.skip_pixels = 1;
  assert(rgba32f(rgb, sizeof(rgb), 1, 1, Format::RGB, Type::U8, unpack, transfer, result));
  assert(near(result[0], 1) && near(result[1], 1) && near(result[2], 1));
  unpack = {}; unpack.alignment = 1;
  const std::uint8_t bgra[] = {1, 2, 3, 255};
  assert(rgba32f(bgra, sizeof(bgra), 1, 1, Format::BGRA, Type::U8, unpack, transfer, result));
  assert(near(result[0], 3.0f / 255) && near(result[2], 1.0f / 255));
  transfer.scale[0] = 2; transfer.bias[0] = 0.25f;
  assert(rgba32f(bgra, sizeof(bgra), 1, 1, Format::BGRA, Type::U8, unpack, transfer, result));
  assert(near(result[0], 6.0f / 255 + 0.25f));
  transfer = {}; transfer.map_color = true;
  for (auto& map : transfer.maps) map = {0.25f, 0.75f};
  const std::uint8_t rgba[] = {255, 0, 255, 0};
  assert(rgba32f(rgba, sizeof(rgba), 1, 1, Format::RGBA, Type::U8, unpack, transfer, result));
  assert(near(result[0], 0.75f) && near(result[1], 0.25f));
  puts("pixel unpack core OK");
}
