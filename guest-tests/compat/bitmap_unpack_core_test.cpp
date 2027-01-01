#include <cassert>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/bitmap_unpack_core.h"
int main() {
  using namespace vexa_pixel;
  Unpack unpack; unpack.alignment = 1;
  const unsigned char bytes[] = {0b10110010, 0b01000000};
  std::vector<float> out;
  assert(bitmap_mask(bytes, sizeof(bytes), 3, 2, unpack, false, out));
  assert(out[0] == 1 && out[4] == 0 && out[8] == 1);
  assert(out[12] == 0 && out[16] == 1 && out[20] == 0);
  unpack.skip_pixels = 1;
  assert(bitmap_mask(bytes, sizeof(bytes), 2, 1, unpack, true, out));
  assert(out[0] == 1 && out[4] == 0);
  auto old = out;
  assert(!bitmap_mask(bytes, 0, 1, 1, unpack, true, out) && out == old);
  puts("bitmap unpack core OK");
}
