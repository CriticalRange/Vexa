#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AHardwareBuffer;

namespace Vexa::X11 {
// A dedicated little-endian X11 connection. Each call is serialized and bounded;
// use from the presentation worker, never the Android UI thread. No Xlib needed.
class PresentConnection {
public:
    PresentConnection();
    ~PresentConnection();
    PresentConnection(const PresentConnection &) = delete;
    PresentConnection &operator=(const PresentConnection &) = delete;

    // An empty path selects VEXA_X11_SOCKET, then VEXA_ROOTFS/tmp/.X11-unix/X0.
    bool Connect(const std::string &socket, std::string &error);
    uint32_t CreateWindow(uint32_t width, uint32_t height, std::string &error);
    // Query on every call: an existing drawable can be resized independently.
    bool GetWindowSize(uint32_t window, uint32_t &width, uint32_t &height, std::string &error);
    bool ImportHardwareBuffer(uint32_t window, uint32_t width, uint32_t height,
                              AHardwareBuffer *buffer, uint32_t &pixmap, std::string &error);
    bool Present(uint32_t window, uint32_t pixmap, uint32_t serial, std::string &error);
    // Send without a round-trip. PollEvents reports asynchronous protocol errors
    // and consumes IdleNotify; an idle pixmap alone may be reused.
    bool QueuePresent(uint32_t window, uint32_t pixmap, uint32_t serial, std::string &error);
    bool PollEvents(uint64_t timeoutNs, int wakeFd, std::string &error);
    bool IsIdle(uint32_t pixmap);
    void Disconnect();
    // timeoutNs=0 polls available packets; UINT64_MAX is clamped to two seconds.
    // False on timeout leaves the pixmap busy and must not permit its reuse.
    bool WaitIdle(uint32_t pixmap, uint64_t timeoutNs, std::string &error);
    // Whether nothing but this window, at exactly this size, is on the screen: no other window over
    // it and no visible pointer. `reason` names what is in the way. False when the server is gone.
    bool FillsScreen(uint32_t window, uint32_t width, uint32_t height, const char *&reason, std::string &error);
    bool FreePixmap(uint32_t pixmap, std::string &error);
    // Unrelated events remain available, rather than being discarded by waits.
    bool TakeEvent(std::vector<uint8_t> &event);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
