#pragma once
// Which parts of a window can be seen. Only calculates, so that guest-tests/compat/visible_area_test.cpp
// can run on the PC.
#include <algorithm>
#include <vector>

namespace Vexa::X11 {
struct Area {
    int left = 0, top = 0, right = 0, bottom = 0;
    bool operator==(const Area &) const = default;
    bool Empty() const { return right <= left || bottom <= top; }
    Area Shifted(int x, int y) const { return {left + x, top + y, right + x, bottom + y}; }
    Area Within(const Area &o) const { return {std::max(left, o.left), std::max(top, o.top), std::min(right, o.right), std::min(bottom, o.bottom)}; }
};

/// `area` without what the `covers` hide, as rectangles that do not overlap.
inline std::vector<Area> Uncovered(const Area &area, const std::vector<Area> &covers) {
    std::vector<Area> seen;
    if (!area.Empty()) seen.push_back(area);
    for (const Area &cover : covers) {
        std::vector<Area> rest;
        for (const Area &part : seen) {
            const Area hidden = part.Within(cover);
            if (hidden.Empty()) {
                rest.push_back(part);
                continue;
            }
            for (const Area &piece : {Area{part.left, part.top, part.right, hidden.top}, Area{part.left, hidden.top, hidden.left, hidden.bottom},
                                      Area{hidden.right, hidden.top, part.right, hidden.bottom}, Area{part.left, hidden.bottom, part.right, part.bottom}})
                if (!piece.Empty()) rest.push_back(piece);
        }
        seen = std::move(rest);
    }
    return seen;
}
} // namespace Vexa::X11
