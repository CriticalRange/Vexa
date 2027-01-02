#pragma once
// The parts of the compositor that only calculate: where the Windows screen is on the phone's, which
// window is in front of which, and what a finger or mouse means to a game. No Android in here, so that
// guest-tests/winedrv/logic_test.cpp can run on the PC.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace Vexa::WineDrv {
struct Box {
    int left = 0, top = 0, right = 0, bottom = 0;
    bool operator==(const Box &) const = default;
    bool Empty() const { return right <= left || bottom <= top; }
};

/// The Windows screen on the view: as large as fits, in the middle; `stretch` fills the view instead.
struct Placement {
    double scaleX = 1, scaleY = 1;
    int left = 0, top = 0;
    bool operator==(const Placement &) const = default;

    static Placement Fit(int width, int height, int viewWidth, int viewHeight, bool stretch) {
        if (width <= 0 || height <= 0 || viewWidth <= 0 || viewHeight <= 0) return {};
        Placement p{double(viewWidth) / width, double(viewHeight) / height};
        if (!stretch) p.scaleX = p.scaleY = std::min(p.scaleX, p.scaleY);
        p.left = int(std::lround((viewWidth - width * p.scaleX) / 2));
        p.top = int(std::lround((viewHeight - height * p.scaleY) / 2));
        return p;
    }
    double X(double viewX) const { return (viewX - left) / scaleX; }
    double Y(double viewY) const { return (viewY - top) / scaleY; }
};

/// Top-level windows from front to back. Processes report the order independently; the latest wins.
class Stack {
public:
    void Set(std::vector<uint32_t> order, uint64_t time) {
        if (time < time_) return;
        time_ = time;
        order_ = std::move(order);
    }
    /// 1 for the one at the very back. Windows the last report did not know are in front of all others.
    int Level(uint32_t window) const {
        const auto found = std::find(order_.begin(), order_.end(), window);
        return found == order_.end() ? int(order_.size()) + 1 : int(order_.end() - found);
    }
    void Clear() { *this = {}; }

private:
    std::vector<uint32_t> order_;
    uint64_t time_ = 0;
};

struct Motion {
    int x, y;   // where the cursor is now
    int dx, dy; // how far the mouse went, even where the cursor could not follow
    bool relative;
};

/// The mouse cursor. Normally this side knows best where it is, so that it follows the finger at once.
/// A game that hides the cursor and keeps putting it back to the middle only wants to know how far
/// the mouse went; then Windows keeps the position.
class Pointer {
public:
    void Screen(int width, int height) {
        width_ = width;
        height_ = height;
        Put(x_, y_);
    }
    void Clip(std::optional<Box> clip) {
        clip_ = clip;
        Put(x_, y_);
    }
    /// `x` and `y` say where Windows has the cursor; they only count after a time of relative motion.
    void Show(bool shown, int x, int y) {
        if (shown == shown_) return;
        if (shown && warped_) Put(x, y);
        shown_ = shown;
        warped_ = false;
    }
    void Warp(int x, int y) {
        Put(x, y);
        if (!shown_) warped_ = true;
    }
    bool Relative() const { return !shown_ && warped_; }

    Motion Move(double dx, double dy) {
        restX_ += dx;
        restY_ += dy;
        const int wholeX = int(restX_), wholeY = int(restY_);
        restX_ -= wholeX;
        restY_ -= wholeY;
        if (!Relative()) Put(x_ + dx, y_ + dy);
        return {X(), Y(), wholeX, wholeY, Relative()};
    }
    /// `first`: a finger comes down, which is no way the mouse went.
    Motion Place(double x, double y, bool first) {
        Motion motion = Move(first ? 0 : x - touchX_, first ? 0 : y - touchY_);
        touchX_ = x;
        touchY_ = y;
        if (!motion.relative) {
            Put(x, y);
            motion.x = X();
            motion.y = Y();
        }
        return motion;
    }
    int X() const { return int(std::floor(x_)); }
    int Y() const { return int(std::floor(y_)); }

private:
    void Put(double x, double y) {
        Box area{0, 0, width_, height_};
        if (clip_) {
            const Box both{std::max(0, clip_->left), std::max(0, clip_->top), std::min(width_, clip_->right), std::min(height_, clip_->bottom)};
            if (!both.Empty()) area = both;
        }
        x_ = std::clamp(x, double(area.left), area.right - 1.0);
        y_ = std::clamp(y, double(area.top), area.bottom - 1.0);
    }

    int width_ = 1280, height_ = 720;
    double x_ = 640, y_ = 360, restX_ = 0, restY_ = 0, touchX_ = 0, touchY_ = 0;
    std::optional<Box> clip_;
    bool shown_ = true, warped_ = false;
};

/// The same turn as x11/quarter_turn.frag: `to` becomes `height` x `width`. Strides are in pixels.
inline void TurnPixels(uint32_t *to, int toStride, const uint32_t *from, int width, int height) {
    for (int y = 0; y < width; ++y)
        for (int x = 0; x < height; ++x) to[y * toStride + x] = from[(height - 1 - x) * width + y];
}
} // namespace Vexa::WineDrv
