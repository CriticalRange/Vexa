#pragma once
// How a game's frames get to the screen: its shared buffers go straight to the phone's compositor,
// turned to the panel's direction (quarter_turn.h), and the phone scales and shows them. The X server
// never sees them. It only owns the windows; the activity asks it where the game's is.
//
// The game's process is the client, the activity that owns the view is the server
// (direct_display.cpp). Every message is one fixed-size record over a local stream socket.
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct AHardwareBuffer;

namespace Vexa::X11 {
enum class DirectType : uint32_t {
    Buffer = 1, // to the server: a buffer's index, size and window; the handle follows, then the server replies Ready
    Ready,
    Present, // to the server: show the buffer `index`
    Release, // to the client: `index`, as presented with `serial`, is no longer read
};
struct DirectMessage {
    static constexpr uint32_t kMagic = 0x32445856; // "VXD2"
    uint32_t magic = kMagic;
    DirectType type{};
    uint32_t index = 0, serial = 0, width = 0, height = 0, window = 0, reserved = 0;
};
static_assert(sizeof(DirectMessage) == 32);
constexpr uint32_t kDirectMaxBuffers = 8;
// Android holds a frame for about 30 ms, from before it is on the screen until the next one is.
constexpr uint32_t kDirectBuffers = 6;

/// Used by one thread. While nobody shows the frames the game runs on, at a display's pace.
class DirectPresenter {
public:
    using Clock = std::chrono::steady_clock;
    using Frames = std::vector<std::pair<uint32_t, uint32_t>>; // index and serial

    DirectPresenter() = default;
    ~DirectPresenter() { Close(); }
    DirectPresenter(const DirectPresenter &) = delete;
    DirectPresenter &operator=(const DirectPresenter &) = delete;

    /// R8G8B8A8 buffers of `height` x `width`, which the caller keeps for as long as this lives.
    void Use(uint32_t window, uint32_t width, uint32_t height, std::vector<AHardwareBuffer *> buffers);
    /// `index` must be a buffer that is free and that the GPU is done with.
    void Present(uint32_t index, uint32_t serial);
    /// The frames that are free again, without waiting.
    Frames Collect();
    /// To wait for the next ones: a descriptor to poll, -1 for none, and how long at most.
    int Fd() const { return fd_; }
    Clock::duration Timeout() const;

private:
    bool Open();
    bool Send(const DirectMessage &message);
    void Close();
    void Lost();

    uint32_t window_ = 0, width_ = 0, height_ = 0;
    std::vector<AHardwareBuffer *> buffers_;
    int fd_ = -1;
    bool told_ = false;
    uint8_t partial_[sizeof(DirectMessage)]{};
    size_t have_ = 0;
    Frames shown_; // with the server
    std::vector<std::pair<Clock::time_point, std::pair<uint32_t, uint32_t>>> unseen_; // free at that time
    Clock::time_point nextTry_{}, lastUnseen_{};
};
} // namespace Vexa::X11
