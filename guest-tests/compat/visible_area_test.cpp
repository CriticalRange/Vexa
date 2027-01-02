// What of a window can be seen, for the layers of x11/direct_display.cpp.
#include "../../app/src/main/cpp/x11/visible_area.h"
#include <cassert>
#include <cstdio>

using Vexa::X11::Area;
using Vexa::X11::Uncovered;

int main() {
  const Area window{2, 3, 14, 12};
  assert(Uncovered(window, {}) == std::vector{window});
  assert(Uncovered({5, 5, 5, 9}, {}).empty());
  assert(Uncovered(window, {{0, 0, 20, 20}}).empty());
  assert(Uncovered(window, {{14, 3, 20, 12}}) == std::vector{window}); // next to it
  assert(Uncovered(window, {{0, 0, 20, 5}}) == (std::vector{Area{2, 5, 14, 12}}));
  const std::vector<Area> covers{{4, 5, 7, 9}, {6, 7, 12, 10}, {0, 0, 3, 4}, {13, 11, 30, 30}};
  const auto parts = Uncovered(window, covers);
  for (int y = 0; y < 20; ++y)
    for (int x = 0; x < 20; ++x) {
      const Area pixel{x, y, x + 1, y + 1};
      bool visible = !pixel.Within(window).Empty();
      for (const auto &cover : covers) visible &= pixel.Within(cover).Empty();
      int times = 0;
      for (const auto &part : parts) times += !pixel.Within(part).Empty();
      assert(times == int(visible)); // every visible pixel once, no other
    }
  puts("PASS the visible parts of a window are exact and do not overlap");
}
