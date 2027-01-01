#include "direct_present.h"

#include <android/hardware_buffer.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace Vexa::X11 {
std::string DirectPresenter::SocketPath() {
    const char *wanted = std::getenv("VEXA_DIRECT_PRESENT"), *cpu = std::getenv("VEXA_X11_CPU_PRESENT");
    if ((wanted && !std::strcmp(wanted, "0")) || (cpu && !std::strcmp(cpu, "1"))) return {};
    if (const char *path = std::getenv("VEXA_X11_SOCKET"); path && *path) return std::string(path) + ".vexa";
    if (const char *root = std::getenv("VEXA_ROOTFS"); root && *root) return std::string(root) + "/tmp/.X11-unix/X0.vexa";
    return {};
}

bool DirectPresenter::Open(const std::string &path, const std::vector<AHardwareBuffer *> &buffers, uint32_t width, uint32_t height) {
    Close();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof address.sun_path || buffers.empty() || buffers.size() > kDirectMaxBuffers) return false;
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
    for (uint32_t n = 0; n < buffers.size(); ++n) {
        DirectMessage message, reply;
        message.type = DirectType::Buffer;
        message.index = n;
        message.width = width;
        message.height = height;
        // The reply comes before the next record is sent: receiving a handle may read past its end.
        if (!Send(message) || AHardwareBuffer_sendHandleToUnixSocket(buffers[n], fd_) ||
            recv(fd_, &reply, sizeof reply, MSG_WAITALL) != static_cast<ssize_t>(sizeof reply) ||
            reply.magic != DirectMessage::kMagic || reply.type != DirectType::Ready || reply.index != n) {
            Close();
            return false;
        }
    }
    return true;
}

bool DirectPresenter::Send(const DirectMessage &message) {
    if (fd_ < 0) return false;
    ssize_t sent;
    do sent = send(fd_, &message, sizeof message, MSG_NOSIGNAL);
    while (sent < 0 && errno == EINTR);
    if (sent == static_cast<ssize_t>(sizeof message)) return true;
    Close();
    return false;
}

bool DirectPresenter::Present(uint32_t index, uint32_t serial) {
    DirectMessage message;
    message.type = DirectType::Present;
    message.index = index;
    message.serial = serial;
    return Send(message);
}

bool DirectPresenter::Hide(uint32_t serial) {
    DirectMessage message;
    message.serial = serial;
    message.type = DirectType::Hide;
    return Send(message);
}

bool DirectPresenter::Poll(std::vector<std::pair<uint32_t, uint32_t>> &released, std::optional<uint32_t> &hidden) {
    while (fd_ >= 0) {
        const ssize_t count = recv(fd_, partial_ + have_, sizeof partial_ - have_, MSG_DONTWAIT);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        if (count <= 0) break;
        if ((have_ += count) < sizeof partial_) continue;
        have_ = 0;
        DirectMessage message;
        std::memcpy(&message, partial_, sizeof message);
        if (message.magic != DirectMessage::kMagic) break;
        if (message.type == DirectType::Release) released.emplace_back(message.index, message.serial);
        else if (message.type == DirectType::Hidden) hidden = message.serial;
        else break;
    }
    Close();
    return false;
}

void DirectPresenter::Close() {
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    have_ = 0;
}
} // namespace Vexa::X11
