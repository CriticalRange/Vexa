#pragma once
// Questions to the X server, over a small connection of our own; no Xlib needed. The server still owns
// the windows and the pointer. It never gets a game's frames, see direct_present.h.
#include "visible_area.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Vexa::X11 {
struct Pointer {
    int x = 0, y = 0, hotX = 0, hotY = 0, width = 0, height = 0; // x, y: the hot spot on the screen
    uint32_t serial = 0; // another one for another image
    bool visible = false;
    std::vector<uint32_t> pixels; // 0xAARRGGBB, premultiplied
};

struct Place {
    int screenWidth = 0, screenHeight = 0;
    Area window;            // on the screen, and possibly partly outside
    std::vector<Area> seen; // what of it neither another window nor an edge hides; empty while it is not shown
    bool operator==(const Place &) const = default;
};

// Each call is serialized and bounded; not for the Android UI thread.
class Client {
public:
    Client();
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    // An empty path selects VEXA_X11_SOCKET, then VEXA_ROOTFS/tmp/.X11-unix/X0.
    bool Connect(const std::string &socket, std::string &error);
    void Disconnect();
    uint32_t CreateWindow(uint32_t width, uint32_t height, std::string &error);
    bool GetWindowSize(uint32_t window, uint32_t &width, uint32_t &height, std::string &error);
    // These two: false when the server is gone.
    bool ReadPointer(Pointer &pointer, std::string &error);
    bool Find(uint32_t window, Place &place, std::string &error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace Vexa::X11
