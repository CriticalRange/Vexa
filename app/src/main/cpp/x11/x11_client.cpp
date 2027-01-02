// Wire layouts: X.Org xorgproto 2024.1, xfixesproto.h and Xproto.h.
#include "x11_client.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace Vexa::X11 {
namespace {
using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
constexpr auto IoLimit = std::chrono::seconds(2);
constexpr size_t MaxPacket = 1 << 20; // a pointer's image of 256x256 is the largest answer
uint16_t Get16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t Get32(const uint8_t *p) { return Get16(p) | (uint32_t(Get16(p + 2)) << 16); }
template<class Buffer> void Put16(Buffer &b, size_t at, uint16_t v) { b[at] = v; b[at + 1] = v >> 8; }
template<class Buffer> void Put32(Buffer &b, size_t at, uint32_t v) { Put16(b, at, v); Put16(b, at + 2, v >> 16); }
Bytes Request(uint8_t opcode, uint8_t minor, size_t bytes) {
    Bytes b(bytes); b[0] = opcode; b[1] = minor; Put16(b, 2, uint16_t(bytes / 4)); return b;
}

int Milliseconds(Deadline deadline) {
    const auto left = deadline - Clock::now();
    if (left <= Clock::duration::zero()) return 0;
    return int(std::min<int64_t>(2000, std::chrono::duration_cast<std::chrono::milliseconds>(left).count() + 1));
}
}

struct Client::Impl {
    std::mutex mutex;
    int fd = -1;
    uint32_t base = 0, mask = 0, root = 0, visual = 0;
    uint8_t rootDepth = 0, xfixes = 0;
    uint16_t maxRequest = 0;
    uint64_t xid = 1, sequence = 0;
    Bytes received;
    std::deque<std::pair<uint16_t, std::string>> requests;
    ~Impl() { if (fd >= 0) close(fd); }

    bool Fail(std::string &error, const std::string &message, bool disconnect = true) {
        error = message;
        if (disconnect && fd >= 0) { close(fd); fd = -1; }
        return false;
    }
    bool Ready(std::string &error) { return fd >= 0 || Fail(error, "X11 connection is closed", false); }
    void Reset() {
        if (fd >= 0) close(fd);
        fd = -1; base = mask = root = visual = 0; rootDepth = xfixes = 0;
        maxRequest = 0; xid = 1; sequence = 0;
        received.clear(); requests.clear();
    }
    bool Poll(int descriptor, short requested, Deadline deadline, std::string &error) {
        for (;;) {
            pollfd p{descriptor, requested, 0};
            const int result = poll(&p, 1, Milliseconds(deadline));
            if (result < 0 && errno == EINTR) { if (Clock::now() >= deadline) return Fail(error, "X11 I/O timed out"); continue; }
            if (result < 0) return Fail(error, "X11 poll: " + std::string(strerror(errno)));
            if (result == 0) return Fail(error, "X11 I/O timed out");
            if (p.revents & requested) return true;
            return Fail(error, "X11 socket disconnected");
        }
    }
    bool Write(const Bytes &b, Deadline deadline, std::string &error) {
        size_t offset = 0;
        while (offset < b.size()) {
            if (!Poll(fd, POLLOUT, deadline, error)) return false;
            const auto n = send(fd, b.data() + offset, b.size() - offset, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (Clock::now() >= deadline) return Fail(error, "X11 send timed out");
                continue;
            }
            if (n <= 0) return Fail(error, "X11 send: " + std::string(n == 0 ? "closed" : strerror(errno)));
            offset += size_t(n);
        }
        return true;
    }
    bool ReadMore(Deadline deadline, std::string &error) {
        if (!Poll(fd, POLLIN, deadline, error)) return false;
        std::array<uint8_t, 8192> bytes;
        ssize_t n;
        do { n = recv(fd, bytes.data(), bytes.size(), MSG_DONTWAIT); } while (n < 0 && errno == EINTR && Clock::now() < deadline);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return ReadMore(deadline, error);
        if (n <= 0) return Fail(error, "X11 receive: " + std::string(n == 0 ? "closed" : strerror(errno)));
        if (received.size() + size_t(n) > MaxPacket + bytes.size()) return Fail(error, "X11 receive buffer exceeds limit");
        received.insert(received.end(), bytes.begin(), bytes.begin() + n);
        return true;
    }
    bool ReadBytes(size_t count, Bytes &out, Deadline deadline, std::string &error) {
        while (received.size() < count) if (!ReadMore(deadline, error)) return false;
        out.assign(received.begin(), received.begin() + count);
        received.erase(received.begin(), received.begin() + count);
        return true;
    }
    bool Packet(Bytes &out, Deadline deadline, std::string &error) {
        while (received.size() < 32) if (!ReadMore(deadline, error)) return false;
        size_t count = 32;
        const uint8_t type = received[0] & 0x7f;
        if (type == 1 || type == 35) {
            const uint32_t extra = Get32(received.data() + 4);
            if (extra > (MaxPacket - 32) / 4) return Fail(error, "X11 packet length exceeds limit");
            count += size_t(extra) * 4;
        }
        return ReadBytes(count, out, deadline, error);
    }
    bool ErrorPacket(const Bytes &b, std::string &error) {
        std::ostringstream text;
        const auto seq = Get16(b.data() + 2);
        text << "X11 protocol error code=" << unsigned(b[1]) << " sequence=" << seq
             << " major=" << unsigned(b[10]) << " minor=" << Get16(b.data() + 8)
             << " resource=" << Get32(b.data() + 4);
        for (auto it = requests.rbegin(); it != requests.rend(); ++it)
            if (it->first == seq) { text << " request=" << it->second; break; }
        return Fail(error, text.str());
    }
    // What arrives between an answer and its question: errors, and news nobody asked for.
    bool Dispatch(const Bytes &packet, std::string &error) {
        if (packet[0] == 0) return ErrorPacket(packet, error);
        return (packet[0] & 0x7f) != 1 || Fail(error, "Unexpected X11 reply");
    }
    bool Send(const Bytes &b, const char *name, Deadline deadline, uint16_t &seq, std::string &error) {
        if (!Ready(error)) return false;
        if (b.size() % 4 || b.size() / 4 > maxRequest) return Fail(error, "X11 request exceeds server limit");
        seq = uint16_t(++sequence);
        requests.emplace_back(seq, name); if (requests.size() > 256) requests.pop_front();
        return Write(b, deadline, error);
    }
    bool Reply(uint16_t seq, Bytes &reply, Deadline deadline, std::string &error) {
        for (;;) {
            Bytes b;
            if (!Packet(b, deadline, error)) return false;
            if (b[0] == 1 && Get16(b.data() + 2) == seq) { reply = std::move(b); return true; }
            if (!Dispatch(b, error)) return false;
        }
    }
    // For questions about resources that may have just gone: an X error is an answer, not a failure.
    enum class Answer { Yes, Refused, Lost };
    Answer Ask(const Bytes &request, const char *name, Bytes &reply, Deadline deadline, std::string &error) {
        uint16_t seq;
        if (!Send(request, name, deadline, seq, error)) return Answer::Lost;
        for (;;) {
            Bytes b;
            if (!Packet(b, deadline, error)) return Answer::Lost;
            if (b[0] <= 1 && Get16(b.data() + 2) == seq) {
                const bool refused = b[0] == 0;
                reply = std::move(b);
                return refused ? Answer::Refused : Answer::Yes;
            }
            if (!Dispatch(b, error)) return Answer::Lost;
        }
    }
    // The pointer's image, in `reply`: its place, size, hot spot and serial number, then its pixels.
    Answer AskPointer(Bytes &reply, Deadline deadline, std::string &error) {
        const auto answer = Ask(Request(xfixes, 4, 4), "XFixesGetCursorImage", reply, deadline, error);
        if (answer == Answer::Yes && reply.size() < 32 + size_t(Get16(reply.data() + 12)) * Get16(reply.data() + 14) * 4) {
            Fail(error, "Malformed pointer image");
            return Answer::Lost;
        }
        return answer;
    }
    // An invisible pointer is one without an opaque pixel.
    static bool Visible(const Bytes &reply) {
        for (size_t at = 32, n = size_t(Get16(reply.data() + 12)) * Get16(reply.data() + 14); n; at += 4, --n)
            if (reply[at + 3]) return true;
        return false;
    }
    bool RoundTrip(Deadline deadline, std::string &error) {
        uint16_t seq; Bytes reply;
        return Send(Request(43, 0, 4), "GetInputFocus barrier", deadline, seq, error) && Reply(seq, reply, deadline, error) &&
               (reply.size() == 32 || Fail(error, "Malformed GetInputFocus reply"));
    }
    uint32_t NewId(std::string &error) {
        uint64_t ordinal = xid++, remaining = ordinal;
        uint32_t expanded = 0;
        for (unsigned bit = 0; bit < 32; ++bit) if (mask & (uint32_t(1) << bit)) {
            expanded |= uint32_t(remaining & 1) << bit; remaining >>= 1;
        }
        if (remaining || !ordinal) { Fail(error, "X11 resource ID space exhausted"); return 0; }
        return base | expanded;
    }
    bool Extension(const char *name, uint8_t &opcode, Deadline deadline, std::string &error) {
        const size_t size = strlen(name);
        auto b = Request(98, 0, 8 + ((size + 3) & ~size_t(3)));
        Put16(b, 4, uint16_t(size)); std::memcpy(b.data() + 8, name, size);
        uint16_t seq; Bytes reply;
        if (!Send(b, name, deadline, seq, error) || !Reply(seq, reply, deadline, error)) return false;
        if (reply.size() != 32 || !reply[8] || reply[9] < 128) return Fail(error, std::string("X11 extension unavailable: ") + name);
        opcode = reply[9]; return true;
    }
    bool Version(uint8_t opcode, uint32_t major, uint32_t minor, Deadline deadline, std::string &error) {
        auto b = Request(opcode, 0, 12); Put32(b, 4, major); Put32(b, 8, minor);
        uint16_t seq; Bytes reply;
        if (!Send(b, "QueryVersion", deadline, seq, error) || !Reply(seq, reply, deadline, error)) return false;
        if (reply.size() != 32 || Get32(reply.data() + 8) < major ||
            (Get32(reply.data() + 8) == major && Get32(reply.data() + 12) < minor))
            return Fail(error, "X11 extension version too old");
        return true;
    }
    // Where a window is in its parent. False: it is gone, or the server is.
    bool Geometry(uint32_t window, Area &area, Deadline deadline, std::string &error) {
        auto b = Request(14, 0, 8); Put32(b, 4, window);
        Bytes reply;
        if (Ask(b, "GetGeometry", reply, deadline, error) != Answer::Yes) return false;
        const int x = int16_t(Get16(reply.data() + 12)), y = int16_t(Get16(reply.data() + 14)), border = Get16(reply.data() + 20);
        area = Area{0, 0, Get16(reply.data() + 16), Get16(reply.data() + 18)}.Shifted(x + border, y + border);
        return true;
    }
    // Whether it has pixels, and it and all around it are mapped.
    bool Viewable(uint32_t window, Deadline deadline, std::string &error) {
        auto b = Request(3, 0, 8); Put32(b, 4, window);
        Bytes reply;
        return Ask(b, "GetWindowAttributes", reply, deadline, error) == Answer::Yes && Get16(reply.data() + 12) == 1 && reply[26] == 2;
    }
    bool Tree(uint32_t window, uint32_t &parent, std::vector<uint32_t> &children, Deadline deadline, std::string &error) {
        auto b = Request(15, 0, 8); Put32(b, 4, window);
        Bytes reply;
        if (Ask(b, "QueryTree", reply, deadline, error) != Answer::Yes) return false;
        parent = Get32(reply.data() + 12);
        children.resize(std::min<size_t>(Get16(reply.data() + 16), (reply.size() - 32) / 4));
        for (size_t n = 0; n < children.size(); ++n) children[n] = Get32(reply.data() + 32 + n * 4);
        return true;
    }
};

Client::Client() : impl_(std::make_unique<Impl>()) {}
Client::~Client() = default;

bool Client::GetWindowSize(uint32_t window, uint32_t &width, uint32_t &height, std::string &error) {
    auto &i = *impl_; std::lock_guard<std::mutex> lock(i.mutex); error.clear();
    width = height = 0;
    if (!i.Ready(error)) return false;
    auto b = Request(14, 0, 8); Put32(b, 4, window);
    uint16_t seq; Bytes reply;
    const auto deadline = Clock::now() + IoLimit;
    if (!i.Send(b, "GetGeometry", deadline, seq, error) || !i.Reply(seq, reply, deadline, error)) return false;
    if (reply.size() != 32 || (reply[1] != 24 && reply[1] != 32))
        return i.Fail(error, "X11 target depth must be 24 or 32");
    width = Get16(reply.data() + 16); height = Get16(reply.data() + 18);
    if (!width || !height) return i.Fail(error, "X11 target has empty geometry", false);
    return true;
}

bool Client::Connect(const std::string &socket, std::string &error) {
    auto &i = *impl_; std::lock_guard<std::mutex> lock(i.mutex); i.Reset(); error.clear();
    std::string path = socket;
    if (path.empty()) { if (const char *p = getenv("VEXA_X11_SOCKET")) path = p; }
    if (path.empty()) { if (const char *p = getenv("VEXA_ROOTFS")) path = std::string(p) + "/tmp/.X11-unix/X0"; }
    sockaddr_un address{}; address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(address.sun_path) || path.find('\0') != std::string::npos)
        return i.Fail(error, "Invalid X11 Unix socket pathname");
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    i.fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (i.fd < 0) return i.Fail(error, "X11 socket: " + std::string(strerror(errno)));
    const auto deadline = Clock::now() + IoLimit;
    if (::connect(i.fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
        if (errno != EINPROGRESS && errno != EAGAIN) return i.Fail(error, "X11 connect: " + std::string(strerror(errno)));
        if (!i.Poll(i.fd, POLLOUT, deadline, error)) return false;
        int result = 0; socklen_t size = sizeof(result);
        if (getsockopt(i.fd, SOL_SOCKET, SO_ERROR, &result, &size) != 0 || result)
            return i.Fail(error, "X11 connect: " + std::string(strerror(result ? result : errno)));
    }
    Bytes hello(12); hello[0] = 'l'; Put16(hello, 2, 11);
    if (!i.Write(hello, deadline, error)) return false;
    Bytes prefix, setup;
    if (!i.ReadBytes(8, prefix, deadline, error)) return false;
    const size_t setupSize = size_t(Get16(prefix.data() + 6)) * 4;
    if (setupSize > MaxPacket || !i.ReadBytes(setupSize, setup, deadline, error))
        return i.Fail(error, error.empty() ? "X11 setup exceeds limit" : error);
    if (prefix[0] != 1) {
        const size_t reasonSize = std::min<size_t>(prefix[1], setup.size());
        return i.Fail(error, "X11 setup refused/authentication required: " + std::string(setup.begin(), setup.begin() + reasonSize));
    }
    if (Get16(prefix.data() + 2) != 11 || setup.size() < 32 || !setup[20]) return i.Fail(error, "Malformed X11 setup");
    i.base = Get32(setup.data() + 4); i.mask = Get32(setup.data() + 8);
    i.maxRequest = Get16(setup.data() + 18);
    if (!i.mask || (i.base & i.mask) || i.maxRequest < 18) return i.Fail(error, "Invalid X11 resource/request limits");
    const size_t formats = 32 + ((size_t(Get16(setup.data() + 16)) + 3) & ~size_t(3));
    size_t offset = formats + size_t(setup[21]) * 8;
    if (offset > setup.size()) return i.Fail(error, "Truncated X11 vendor/pixmap formats");
    for (unsigned screen = 0; screen < setup[20]; ++screen) {
        if (setup.size() - offset < 40) return i.Fail(error, "Truncated X11 screen");
        const auto *s = setup.data() + offset;
        if (screen == 0) { i.root = Get32(s); i.visual = Get32(s + 32); i.rootDepth = s[38]; }
        const auto depths = s[39]; offset += 40;
        for (unsigned depth = 0; depth < depths; ++depth) {
            if (setup.size() - offset < 8) return i.Fail(error, "Truncated X11 depth");
            const size_t visuals = Get16(setup.data() + offset + 2);
            offset += 8;
            if (visuals > (setup.size() - offset) / 24) return i.Fail(error, "Truncated X11 visual list");
            offset += visuals * 24;
        }
    }
    bool format32 = false;
    for (unsigned n = 0; n < setup[21]; ++n)
        if (setup[formats + n * 8] == i.rootDepth && setup[formats + n * 8 + 1] == 32) format32 = true;
    if (!i.root || !i.visual || (i.rootDepth != 24 && i.rootDepth != 32) || !format32)
        return i.Fail(error, "X11 default screen needs a 24/32-depth, 32-bpp visual");
    return i.Extension("XFIXES", i.xfixes, deadline, error) && i.Version(i.xfixes, 2, 0, deadline, error);
}

uint32_t Client::CreateWindow(uint32_t width, uint32_t height, std::string &error) {
    auto &i = *impl_; std::lock_guard<std::mutex> lock(i.mutex); error.clear();
    if (!i.Ready(error)) return 0;
    if (!width || !height || width > 32767 || height > 32767) { i.Fail(error, "Invalid X11 window dimensions", false); return 0; }
    const auto window = i.NewId(error); if (!window) return 0;
    auto b = Request(1, i.rootDepth, 32); Put32(b, 4, window); Put32(b, 8, i.root);
    Put16(b, 16, uint16_t(width)); Put16(b, 18, uint16_t(height)); Put16(b, 22, 1); // InputOutput
    Put32(b, 24, i.visual);
    const auto deadline = Clock::now() + IoLimit; uint16_t seq;
    if (!i.Send(b, "CreateWindow", deadline, seq, error)) return 0;
    b = Request(8, 0, 8); Put32(b, 4, window);
    if (!i.Send(b, "MapWindow", deadline, seq, error) || !i.RoundTrip(deadline, error)) return 0;
    return window;
}

void Client::Disconnect() {
    auto &i = *impl_; std::lock_guard<std::mutex> lock(i.mutex);
    i.Reset();
}

bool Client::ReadPointer(Pointer &pointer, std::string &error) {
    auto &i = *impl_; std::lock_guard<std::mutex> lock(i.mutex); error.clear();
    if (!i.Ready(error)) return false;
    const auto deadline = Clock::now() + IoLimit;
    Bytes reply;
    const auto answer = i.AskPointer(reply, deadline, error);
    if (answer == Impl::Answer::Lost) return false;
    if (answer == Impl::Answer::Refused) { pointer.visible = false; return true; }
    pointer.x = int16_t(Get16(reply.data() + 8));
    pointer.y = int16_t(Get16(reply.data() + 10));
    const auto serial = Get32(reply.data() + 20);
    if (serial == pointer.serial && !pointer.pixels.empty()) return true;
    pointer.serial = serial;
    pointer.width = Get16(reply.data() + 12);
    pointer.height = Get16(reply.data() + 14);
    pointer.hotX = Get16(reply.data() + 16);
    pointer.hotY = Get16(reply.data() + 18);
    pointer.visible = Impl::Visible(reply);
    pointer.pixels.resize(size_t(pointer.width) * pointer.height);
    for (size_t n = 0; n < pointer.pixels.size(); ++n) pointer.pixels[n] = Get32(reply.data() + 32 + n * 4);
    return true;
}

bool Client::Find(uint32_t window, Place &place, std::string &error) {
    auto &i = *impl_; std::lock_guard<std::mutex> lock(i.mutex); error.clear();
    place = {};
    if (!i.Ready(error)) return false;
    const auto deadline = Clock::now() + IoLimit;
    // A window that goes in the middle of this is one that is not shown.
    const auto hidden = [&] { place.seen.clear(); return i.fd >= 0; };
    Area screen, area;
    if (!i.Geometry(i.root, screen, deadline, error)) return hidden();
    place.screenWidth = screen.right;
    place.screenHeight = screen.bottom;
    if (!i.Viewable(window, deadline, error) || !i.Geometry(window, area, deadline, error)) return hidden();
    // From the window outwards. `area`, `clip` and `covers` are always in the coordinates of its parent.
    Area clip = area;
    std::vector<Area> covers;
    std::vector<uint32_t> children;
    uint32_t parent = 0, next = 0;
    if (!i.Tree(window, parent, children, deadline, error)) return hidden();
    for (uint32_t child = window; parent; child = parent, parent = next) {
        if (!i.Tree(parent, next, children, deadline, error)) return hidden();
        // Later ones are in front.
        auto other = std::find(children.begin(), children.end(), child);
        if (other == children.end()) return hidden();
        while (++other != children.end()) {
            Area cover;
            // Wine keeps windows of one pixel for itself.
            if (i.Viewable(*other, deadline, error) && i.Geometry(*other, cover, deadline, error) &&
                cover.right - cover.left > 1 && cover.bottom - cover.top > 1) covers.push_back(cover);
            if (i.fd < 0) return false;
        }
        Area around;
        if (!i.Geometry(parent, around, deadline, error)) return hidden();
        clip = clip.Within({0, 0, around.right - around.left, around.bottom - around.top});
        area = area.Shifted(around.left, around.top);
        clip = clip.Shifted(around.left, around.top);
        for (auto &cover : covers) cover = cover.Shifted(around.left, around.top);
    }
    place.window = area;
    place.seen = Uncovered(clip, covers);
    return true;
}
}
