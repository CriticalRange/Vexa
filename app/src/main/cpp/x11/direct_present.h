#pragma once
// Frames straight to the phone's compositor. Normally the X server draws each finished frame once
// more onto the screen's surface. When the game's window is all there is to see, its shared
// buffers can be handed to Android instead, turned to the panel's direction (quarter_turn.h), and
// the phone scales and shows them itself.
//
// The game's process is the client, the activity that owns the view is the server
// (direct_display.cpp). Every message is one fixed-size record over a local stream socket.
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct AHardwareBuffer;

namespace Vexa::X11 {
enum class DirectType : uint32_t {
    Buffer = 1, // to the server: a buffer's index and size; the handle follows, then the server replies Ready
    Ready,
    Present, // to the server: show the buffer `index`
    Hide,    // to the server: take the layer away; it replies Hidden, with the same serial, once nothing is shown
    Hidden,
    Release, // to the client: `index` is no longer read, if it was not presented again since `serial`
};
struct DirectMessage {
    static constexpr uint32_t kMagic = 0x31445856; // "VXD1"
    uint32_t magic = kMagic;
    DirectType type{};
    uint32_t index = 0, serial = 0, width = 0, height = 0;
    uint32_t reserved[2]{};
};
static_assert(sizeof(DirectMessage) == 32);
constexpr uint32_t kDirectMaxBuffers = 8;

class DirectPresenter {
public:
    DirectPresenter() = default;
    ~DirectPresenter() { Close(); }
    DirectPresenter(const DirectPresenter &) = delete;
    DirectPresenter &operator=(const DirectPresenter &) = delete;

    /// The server's socket, next to the X server's. Empty when direct frames are turned off.
    static std::string SocketPath();
    /// Connects and hands over the buffers. False when the view is not there or refuses.
    bool Open(const std::string &path, const std::vector<AHardwareBuffer *> &buffers, uint32_t width, uint32_t height);
    bool Present(uint32_t index, uint32_t serial);
    /// `serial`: the last one presented. Everything up to it is free when Hidden returns it.
    bool Hide(uint32_t serial);
    /// Collects what arrived, without waiting. False when the connection is gone.
    bool Poll(std::vector<std::pair<uint32_t, uint32_t>> &released, std::optional<uint32_t> &hidden);
    void Close();
    int Fd() const { return fd_; }

private:
    bool Send(const DirectMessage &message);
    int fd_ = -1;
    uint8_t partial_[sizeof(DirectMessage)]{};
    size_t have_ = 0;
};
} // namespace Vexa::X11
