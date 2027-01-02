#include "direct_present.h"

#include <algorithm>
#include <android/hardware_buffer.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace Vexa::X11 {
namespace {
using namespace std::chrono_literals;
constexpr auto kRetryEvery = 500ms, kUnseenFrame = 16ms;

// The activity's socket, next to the X server's.
std::string SocketPath() {
    if (const char *path = std::getenv("VEXA_X11_SOCKET"); path && *path) return std::string(path) + ".vexa";
    if (const char *root = std::getenv("VEXA_ROOTFS"); root && *root) return std::string(root) + "/tmp/.X11-unix/X0.vexa";
    return {};
}
} // namespace

void DirectPresenter::Use(uint32_t window, uint32_t width, uint32_t height, std::vector<AHardwareBuffer *> buffers) {
    window_ = window;
    width_ = width;
    height_ = height;
    buffers_ = std::move(buffers);
}

bool DirectPresenter::Open() {
    const std::string path = SocketPath();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof address.sun_path || buffers_.empty() || buffers_.size() > kDirectMaxBuffers) return false;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd_ < 0) return false;
    // The activity answers at once or not at all; a frame must not wait for it.
    const timeval limit{0, 300000};
    setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    if (connect(fd_, reinterpret_cast<sockaddr *>(&address), sizeof address)) {
        Close();
        return false;
    }
    for (uint32_t n = 0; n < buffers_.size(); ++n) {
        DirectMessage message, reply;
        message.type = DirectType::Buffer;
        message.index = n;
        message.width = width_;
        message.height = height_;
        message.window = window_;
        // The reply comes before the next record is sent: receiving a handle may read past its end.
        if (!Send(message) || AHardwareBuffer_sendHandleToUnixSocket(buffers_[n], fd_) ||
            recv(fd_, &reply, sizeof reply, MSG_WAITALL) != static_cast<ssize_t>(sizeof reply) ||
            reply.magic != DirectMessage::kMagic || reply.type != DirectType::Ready || reply.index != n) {
            Close();
            return false;
        }
    }
    return true;
}

void DirectPresenter::Present(uint32_t index, uint32_t serial) {
    const auto now = Clock::now();
    if (fd_ < 0 && now >= nextTry_) {
        nextTry_ = now + kRetryEvery;
        const bool open = Open();
        if (open || !told_)
            std::fprintf(stderr, open ? "[VEXA][DISPLAY] frames go straight to the display\n" : "[VEXA][DISPLAY] nobody shows the frames yet\n");
        std::fflush(stderr);
        told_ = true;
    }
    DirectMessage message;
    message.type = DirectType::Present;
    message.index = index;
    message.serial = serial;
    if (fd_ >= 0) {
        shown_.emplace_back(index, serial);
        if (!Send(message)) Lost();
        return;
    }
    lastUnseen_ = std::max(now, lastUnseen_ + kUnseenFrame);
    unseen_.push_back({lastUnseen_, {index, serial}});
}

DirectPresenter::Frames DirectPresenter::Collect() {
    Frames free;
    while (fd_ >= 0) {
        const ssize_t count = recv(fd_, partial_ + have_, sizeof partial_ - have_, MSG_DONTWAIT);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (count <= 0) {
            Lost();
            break;
        }
        if ((have_ += count) < sizeof partial_) continue;
        have_ = 0;
        DirectMessage message;
        std::memcpy(&message, partial_, sizeof message);
        const auto found = std::find(shown_.begin(), shown_.end(), std::pair(message.index, message.serial));
        if (message.magic != DirectMessage::kMagic || message.type != DirectType::Release || found == shown_.end()) {
            Lost();
            break;
        }
        free.push_back(*found);
        shown_.erase(found);
    }
    const auto now = Clock::now();
    std::erase_if(unseen_, [&](const auto &item) {
        if (item.first > now) return false;
        free.push_back(item.second);
        return true;
    });
    return free;
}

DirectPresenter::Clock::duration DirectPresenter::Timeout() const {
    Clock::duration left = 1s;
    for (const auto &item : unseen_) left = std::min(left, item.first - Clock::now());
    return std::max(left, Clock::duration::zero());
}

bool DirectPresenter::Send(const DirectMessage &message) {
    ssize_t sent;
    do sent = send(fd_, &message, sizeof message, MSG_NOSIGNAL);
    while (sent < 0 && errno == EINTR);
    return sent == static_cast<ssize_t>(sizeof message);
}

// Android may still show the last frame for a moment. A tear in it is better than a game that stops.
void DirectPresenter::Lost() {
    Close();
    std::fprintf(stderr, "[VEXA][DISPLAY] the game view went away\n");
    std::fflush(stderr);
    for (const auto &frame : shown_) {
        lastUnseen_ = std::max(Clock::now(), lastUnseen_ + kUnseenFrame);
        unseen_.push_back({lastUnseen_, frame});
    }
    shown_.clear();
}

void DirectPresenter::Close() {
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    have_ = 0;
}
} // namespace Vexa::X11
