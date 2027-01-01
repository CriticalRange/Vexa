#include <cassert>
#include <cstdio>
#include "../../third_party/FEX/ThunkLibs/libGL/legacy_interleaved_layout.h"

int main() {
  using namespace VexaInterleaved;
  static_assert(sizeof(layouts) / sizeof(layouts[0]) == 14);
  for (const auto &l : layouts) {
    assert(l.vertex != absent && l.vertex + 4U * l.vertexSize <= l.stride);
    if (l.tex != absent) assert(l.tex + 4U * l.texSize <= l.stride);
    if (l.normal != absent) assert(l.normal + 12U <= l.stride);
    if (l.color != absent) assert(l.color + (l.byteColor ? l.colorSize : 4U * l.colorSize) <= l.stride);
  }
  assert(layouts[9].stride == 24 && layouts[9].color == 8 && layouts[9].vertex == 12);
  assert(layouts[13].stride == 60 && layouts[13].texSize == 4 && layouts[13].vertexSize == 4);
  puts("interleaved layouts OK");
}
