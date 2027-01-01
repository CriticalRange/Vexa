#include <algorithm>
#include <cassert>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/raster_position_core.h"
using GLdouble = double;
using GLfloat = float;
using GLint = int;
using GLshort = short;
#define VEXA_GL_GUEST_EXPORT extern "C"
static vexa_raster::Position position;
static vexa_raster::Input input;
static bool recording;
static vexa_raster::Vec4 recorded;
static vexa_raster::Position& VexaRasterPosition() { return position; }
static vexa_raster::Input VexaRasterInput() { return input; }
static bool VexaRasterRecord(const vexa_raster::Vec4& value) {
  if (!recording) return false;
  recorded = value; return true;
}
#include "../../third_party/FEX/ThunkLibs/libGL/raster_position_guest.inc"

int main() {
  input.modelview = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
  input.projection = input.modelview; input.viewport = {0,0,200,100};
  glRasterPos2i(0, 0);
  double value[4]{}; unsigned count = 0;
  assert(VexaRasterQuery(0x0B07, value, count) && count == 4);
  assert(value[0] == 100 && value[1] == 50 && value[2] == 0.5);
  const GLfloat v[] = {0.5f, 0, 0, 2};
  recording = true; glRasterPos4fv(v);
  assert(recorded[0] == 0.5 && recorded[3] == 2);
  assert(VexaRasterQuery(0x0B07, value, count) && value[0] == 100);
  recording = false; glRasterPos3s(2, 0, 0);
  assert(VexaRasterQuery(0x0B08, value, count) && count == 1 && value[0] == 0);
  puts("raster guest adapter OK");
}
