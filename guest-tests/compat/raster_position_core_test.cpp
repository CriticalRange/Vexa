#include <cassert>
#include <cmath>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/raster_position_core.h"

using namespace vexa_raster;
static Mat4 identity() { return {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}; }
static bool near(double a, double b) { return std::abs(a - b) < 1e-8; }

int main() {
  Input in;
  in.modelview = identity(); in.projection = identity();
  in.viewport = {10, 20, 800, 600}; in.depth_range = {0.2, 0.8};
  in.color = {0.3, 0.4, 0.5, 0.6}; in.texcoord = {0.1, 0.2, 0.3, 0.4};
  Position out;
  assert(raster_pos(out, in, {0.0, 0.0, 0.0, 1.0}));
  assert(out.valid && near(out.window[0], 410) && near(out.window[1], 320));
  assert(near(out.window[2], 0.5) && near(out.window[3], 1));
  assert(out.color == in.color && out.texcoord == in.texcoord);
  const Position saved = out;
  assert(!raster_pos(out, in, {2.0, 0.0, 0.0, 1.0}));
  assert(!out.valid && out.window == saved.window && out.color == saved.color);

  // Eye-space clip plane x >= 0 and a translated modelview.
  in.clip_enabled[0] = true; in.clip_planes[0] = {1, 0, 0, 0};
  in.modelview[12] = -0.5;
  assert(!raster_pos(out, in, {0, 0, 0, 1}));
  assert(raster_pos(out, in, {1, 0, 0, 1}));
  assert(near(out.window[0], 610));

  // Perspective division preserves clip-space w in the result.
  in.clip_enabled[0] = false; in.modelview = identity();
  in.projection = identity(); in.projection[15] = 2;
  assert(raster_pos(out, in, {1, 0, 0, 1}));
  assert(near(out.window[0], 610) && near(out.window[3], 2));
  in.depth_range = {1, 0};
  assert(raster_pos(out, in, {0, 0, 1, 1}));
  assert(near(out.window[2], 0.25));
  puts("raster position core OK");
}
