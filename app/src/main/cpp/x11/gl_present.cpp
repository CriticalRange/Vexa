// Presents the frames of OpenGL programs. The GL translator (FEX's libGL host half) loads these
// functions by name, draws into the buffers it gets here and hands them back with a fence.
//
// As in vulkan_wsi.cpp a worker waits for the GPU, so that the game does not have to, and decides
// between the two ways to the screen: straight to Android when the game's window is all there is to
// see (direct_present.h, turned buffers), otherwise through the X server.
#include "direct_present.h"
#include "gl_present.h"
#include "x11_present.h"
#include "../runtime/frame_counter.h"

#include <android/hardware_buffer.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <vector>

#define EXPORT extern "C" __attribute__((visibility("default")))

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void Log(const char *what, const std::string &why) { std::fprintf(stderr, "[VEXA][GLX] %s%s%s\n", what, why.empty() ? "" : ": ", why.c_str()); }

// The buffers of one window at one size, and the worker that shows them.
class Chain {
    struct Buffer {
        AHardwareBuffer *memory = nullptr;
        uint32_t pixmap = 0; // 0: for Android
        uint32_t serial = 0;
        bool busy = false;
    };
    struct Job {
        Buffer *buffer;
        int fence;
    };
    static constexpr auto kCheckEvery = 500ms, kRetryEvery = 2000ms, kSizeEvery = 200ms;

public:
    const uint32_t window, width, height;

    Chain(uint32_t window, uint32_t width, uint32_t height) : window(window), width(width), height(height) {}
    ~Chain() {
        if (worker_.joinable()) {
            {
                std::lock_guard lock(mutex_);
                stop_ = true;
            }
            Wake();
            worker_.join();
        }
        presenter_.Close();
        for (auto &buffer : x_)
            if (buffer.memory) AHardwareBuffer_release(buffer.memory);
        for (auto &buffer : direct_)
            if (buffer.memory) AHardwareBuffer_release(buffer.memory);
        for (const auto &job : jobs_)
            if (job.fence >= 0) close(job.fence);
        for (const int fd : {wake_, events_})
            if (fd >= 0) close(fd);
    }

    bool Start() {
        std::string error;
        if (!connection_.Connect("", error)) return Log("connect", error), false;
        for (auto &buffer : x_) {
            // BGRA_8888 is what the X server draws from; Android's compositor must never see it.
            if (!Allocate(buffer, 5, width, height, AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE)) return false;
            if (!connection_.ImportHardwareBuffer(window, width, height, buffer.memory, buffer.pixmap, error)) return Log("import", error), false;
        }
        wake_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        events_ = epoll_create1(EPOLL_CLOEXEC);
        if (wake_ < 0 || events_ < 0) return false;
        Watch(wake_);
        currentWidth = width;
        currentHeight = height;
        worker_ = std::thread([this] { Work(); });
        return true;
    }

    AHardwareBuffer *Acquire(int *turned) {
        std::unique_lock lock(mutex_);
        const auto deadline = Clock::now() + 2s;
        for (;;) {
            if (failed_) return nullptr;
            const bool straight = straight_;
            Buffer *set = straight ? direct_ : x_;
            const size_t count = straight ? std::size(direct_) : std::size(x_);
            for (size_t i = 0; i < count; ++i)
                if (!set[i].busy) {
                    set[i].busy = true;
                    drawing_ = &set[i];
                    *turned = straight;
                    return set[i].memory;
                }
            if (freed_.wait_until(lock, deadline) == std::cv_status::timeout) {
                Log("no buffer became free", "");
                return nullptr;
            }
        }
    }

    bool Present(int fence) {
        {
            std::lock_guard lock(mutex_);
            if (!drawing_ || failed_) {
                if (fence >= 0) close(fence);
                return false;
            }
            drawing_->serial = ++serial_;
            jobs_.push_back({drawing_, fence});
            drawing_ = nullptr;
        }
        Wake();
        return true;
    }

    // The window's size as the worker last saw it. 0: the window is gone.
    std::atomic<uint32_t> currentWidth{0}, currentHeight{0};

private:
    static bool Allocate(Buffer &buffer, uint32_t format, uint32_t width, uint32_t height, uint64_t usage) {
        AHardwareBuffer_Desc description{};
        description.width = width;
        description.height = height;
        description.layers = 1;
        description.format = format;
        description.usage = usage;
        if (!AHardwareBuffer_allocate(&description, &buffer.memory) && buffer.memory) return true;
        buffer.memory = nullptr;
        Log("AHardwareBuffer allocation failed", "");
        return false;
    }
    void Watch(int fd) {
        epoll_event wanted{EPOLLIN, {}};
        epoll_ctl(events_, EPOLL_CTL_ADD, fd, &wanted);
    }
    void Wake() {
        const uint64_t one = 1;
        [[maybe_unused]] const auto written = write(wake_, &one, sizeof one);
    }
    void Free(Buffer &buffer) {
        {
            std::lock_guard lock(mutex_);
            buffer.busy = false;
        }
        freed_.notify_all();
    }
    void Choose(bool straight) {
        std::lock_guard lock(mutex_);
        straight_ = straight;
    }
    void Tell(const char *reason) {
        if (reason == told_) return;
        told_ = reason;
        Log(reason ? "frames go through the X server" : "frames go straight to the display", reason ? reason : "");
    }

    const char *Obstacle() {
        if (path_.empty()) return "direct frames are turned off";
        std::string error;
        const char *reason = nullptr;
        if (!Probe()) return "the X server does not answer";
        if (!probe_.FillsScreen(window, width, height, reason, error)) {
            probing_ = false;
            return "the X server does not answer";
        }
        if (reason || presenter_.Fd() >= 0) return reason;
        std::vector<AHardwareBuffer *> buffers;
        for (auto &buffer : direct_) {
            // Only RGBA: the compositor aborts on BGRA. Turned, because the display hardware is slow at it.
            if (!buffer.memory && !Allocate(buffer, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, height, width,
                                            AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY))
                return "no memory for its buffers";
            buffers.push_back(buffer.memory);
        }
        if (!presenter_.Open(path_, buffers, width, height)) {
            nextCheck_ = Clock::now() + kRetryEvery;
            return "the game view is not ready";
        }
        Watch(presenter_.Fd());
        return nullptr;
    }
    bool Probe() {
        std::string error;
        return probing_ || (probing_ = probe_.Connect("", error));
    }
    void Check() {
        const auto now = Clock::now();
        if (now < nextCheck_) return;
        nextCheck_ = now + kCheckEvery;
        const char *reason = Obstacle();
        Tell(reason);
        if (!reason) {
            hiding_ = false;
            Choose(true);
        } else if (straight_) Leave(300ms); // the picture stays a moment for the X server to take over
    }
    void Leave(Clock::duration hideAfter) {
        Choose(false);
        hiding_ = presenter_.Fd() >= 0;
        hideAt_ = Clock::now() + hideAfter;
        freed_.notify_all();
    }
    void Lost() {
        presenter_.Close();
        nextCheck_ = Clock::now() + kRetryEvery;
        Leave(0ms);
        for (auto &buffer : direct_)
            if (Shown(buffer)) Free(buffer);
        Tell("the game view went away");
    }
    // Neither with the game nor waiting for the GPU.
    bool Shown(const Buffer &buffer) {
        std::lock_guard lock(mutex_);
        if (!buffer.busy || &buffer == drawing_) return false;
        for (const auto &job : jobs_)
            if (job.buffer == &buffer) return false;
        return true;
    }

    void Deliver(Buffer &buffer) {
        if (!buffer.pixmap) {
            if (straight_ && presenter_.Present(static_cast<uint32_t>(&buffer - direct_), buffer.serial)) {
                lastDirect_ = buffer.serial;
                Vexa_FrameShown();
                return;
            }
            if (straight_) Lost();
            return Free(buffer); // the layer just went away; the next frame takes the other way
        }
        std::string error;
        if (!connection_.QueuePresent(window, buffer.pixmap, buffer.serial, error)) return Fail("present", error);
        Vexa_FrameShown();
        if (hiding_) hideAt_ = std::min(hideAt_, Clock::now() + 50ms);
    }
    void Fail(const char *what, const std::string &why) {
        Log(what, why);
        connection_.Disconnect();
        {
            std::lock_guard lock(mutex_);
            failed_ = true;
        }
        freed_.notify_all();
    }

    void Service() {
        for (auto &buffer : x_)
            if (Shown(buffer) && connection_.IsIdle(buffer.pixmap)) Free(buffer);
        if (presenter_.Fd() >= 0) {
            std::vector<std::pair<uint32_t, uint32_t>> released;
            std::optional<uint32_t> hidden;
            const bool alive = presenter_.Poll(released, hidden);
            for (const auto &[index, serial] : released)
                if (index < std::size(direct_) && direct_[index].serial == serial && Shown(direct_[index])) Free(direct_[index]);
            if (hidden)
                for (auto &buffer : direct_)
                    if (Shown(buffer) && static_cast<int32_t>(buffer.serial - *hidden) <= 0) Free(buffer);
            if (!alive) Lost();
        }
        if (hiding_ && Clock::now() >= hideAt_) {
            hiding_ = false;
            if (!presenter_.Hide(lastDirect_)) Lost();
        }
        if (const auto now = Clock::now(); now >= nextSize_) {
            nextSize_ = now + kSizeEvery;
            uint32_t w = 0, h = 0;
            std::string error;
            if (Probe()) {
                if (!probe_.GetWindowSize(window, w, h, error)) probing_ = false, w = h = 0;
                currentWidth = w;
                currentHeight = h;
            }
        }
    }

    void Work() {
        int watched = -1;
        for (;;) {
            uint64_t count;
            while (read(wake_, &count, sizeof count) == sizeof count) {}
            Job job{};
            {
                std::lock_guard lock(mutex_);
                if (stop_ || failed_) return;
                if (!jobs_.empty()) job = jobs_.front();
            }
            bool finished = job.buffer && job.fence < 0;
            if (job.buffer && !finished) {
                pollfd fence{job.fence, POLLIN, 0};
                finished = poll(&fence, 1, 0) != 0;
                if (!finished && watched != job.fence) Watch(watched = job.fence);
            }
            if (finished) {
                if (job.fence >= 0) close(job.fence); // closing takes it off the list, too
                watched = -1;
                {
                    std::lock_guard lock(mutex_);
                    jobs_.pop_front();
                }
                Check();
                Deliver(*job.buffer);
                continue;
            }
            std::string error;
            // Without frames there is nothing to hurry for, but a window may come over the game.
            if (!connection_.PollEvents(std::chrono::nanoseconds(hiding_ ? 20ms : 100ms).count(), events_, error)) return Fail("events", error);
            Service();
            if (straight_) Check();
        }
    }

    const std::string path_ = Vexa::X11::DirectPresenter::SocketPath();
    Vexa::X11::PresentConnection connection_, probe_; // a question must not wait for, or break, the frames
    Vexa::X11::DirectPresenter presenter_;
    // Android holds a buffer for some 30 ms, four frames at 144 Hz.
    Buffer x_[3], direct_[6];
    int wake_ = -1, events_ = -1;

    std::mutex mutex_;
    std::condition_variable freed_;
    std::deque<Job> jobs_;
    Buffer *drawing_ = nullptr;
    uint32_t serial_ = 0;
    bool stop_ = false, failed_ = false;
    bool straight_ = false; // written by the worker alone

    // The worker's own.
    bool probing_ = false, hiding_ = false;
    uint32_t lastDirect_ = 0;
    Clock::time_point nextCheck_{}, nextSize_{}, hideAt_{};
    const char *told_ = "";
    std::thread worker_;
};

// What one GL context presents.
struct Presenter {
    std::unique_ptr<Chain> chain;
    Vexa::X11::PresentConnection connection;
    bool connected = false;
};

std::mutex pbufferMutex;
std::vector<std::pair<uint32_t, uint32_t>> pbuffers;
} // namespace

uint32_t Vexa::X11::AddGlPbuffer(uint32_t width, uint32_t height) {
    std::lock_guard lock(pbufferMutex);
    pbuffers.emplace_back(width, height);
    return kGlPbuffer + static_cast<uint32_t>(pbuffers.size() - 1);
}

EXPORT void *Vexa_GlCreate() { return new Presenter; }
EXPORT void Vexa_GlDestroy(void *handle) { delete static_cast<Presenter *>(handle); }

EXPORT int Vexa_GlSize(void *handle, uint32_t window, uint32_t *width, uint32_t *height) {
    if (!handle || !window || !width || !height) return 0;
    if (window >= Vexa::X11::kGlPbuffer) {
        std::lock_guard lock(pbufferMutex);
        const auto index = window - Vexa::X11::kGlPbuffer;
        if (index >= pbuffers.size()) return 0;
        std::tie(*width, *height) = pbuffers[index];
        return 1;
    }
    auto &p = *static_cast<Presenter *>(handle);
    if (p.chain && p.chain->window == window) {
        *width = p.chain->currentWidth;
        *height = p.chain->currentHeight;
        if (*width && *height) return 1;
    }
    std::string error;
    if (!p.connected && !(p.connected = p.connection.Connect("", error))) return Log("connect", error), 0;
    if (p.connection.GetWindowSize(window, *width, *height, error)) return 1;
    return Log("geometry", error), 0;
}

EXPORT AHardwareBuffer *Vexa_GlAcquire(void *handle, uint32_t window, uint32_t width, uint32_t height, int *turned) {
    if (!handle || !window || window >= Vexa::X11::kGlPbuffer || !width || !height) return nullptr;
    auto &chain = static_cast<Presenter *>(handle)->chain;
    if (!chain || chain->window != window || chain->width != width || chain->height != height) {
        chain.reset();
        auto fresh = std::make_unique<Chain>(window, width, height);
        if (!fresh->Start()) return nullptr;
        chain = std::move(fresh);
    }
    return chain->Acquire(turned);
}

EXPORT int Vexa_GlPresent(void *handle, uint32_t window, int fence) {
    auto *p = static_cast<Presenter *>(handle);
    if (p && p->chain && p->chain->window == window) return p->chain->Present(fence);
    if (fence >= 0) close(fence);
    return 0;
}
