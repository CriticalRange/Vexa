// Presents the frames of OpenGL programs. The GL translator (FEX's libGL host half) loads these
// functions by name, draws into the buffers it gets here and hands them back with a fence.
//
// As in vulkan_wsi.cpp a worker waits for the GPU, so that the game does not have to, and sends the frame
// on, straight to Android: through direct_present.h for a window of the X server, and through
// winedrv/pixel_stream.h for one of Wine's driver without it.
#include "direct_present.h"
#include "gl_present.h"
#include "x11_client.h"
#include "../runtime/frame_counter.h"
#include "../winedrv/pixel_stream.h"

#include <android/hardware_buffer.h>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <poll.h>
#include <sys/eventfd.h>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <variant>
#include <vector>

#define EXPORT extern "C" __attribute__((visibility("default")))

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void Log(const char *what, const std::string &why) { std::fprintf(stderr, "[VEXA][GLX] %s%s%s\n", what, why.empty() ? "" : ": ", why.c_str()); }

struct DriverSurface {
    uint64_t id;
    uint32_t width, height;
};
std::mutex driverMutex;
std::vector<DriverSurface> driverSurfaces; // kept: a process has few

bool IsDriver(uint32_t window) { return window >= Vexa::X11::kGlDriver && window < Vexa::X11::kGlPbuffer; }
DriverSurface FindDriver(uint32_t window) {
    std::lock_guard lock(driverMutex);
    const auto index = window - Vexa::X11::kGlDriver;
    return index < driverSurfaces.size() ? driverSurfaces[index] : DriverSurface{};
}
DriverSurface &AddDriver(uint64_t id) { // with the lock held
    const auto found = std::find_if(driverSurfaces.begin(), driverSurfaces.end(), [&](const auto &s) { return s.id == id; });
    return found != driverSurfaces.end() ? *found : driverSurfaces.emplace_back(DriverSurface{id, 0, 0});
}

// DirectPresenter's counterpart for a surface of Wine's driver. Without the app every frame is free at once.
class DriverPresenter {
public:
    DriverPresenter() { stream_.fd = -1; }
    ~DriverPresenter() { vexa_stream_close(&stream_); }
    DriverPresenter(const DriverPresenter &) = delete;
    DriverPresenter &operator=(const DriverPresenter &) = delete;

    void Use(uint32_t window, uint32_t width, uint32_t height, std::vector<AHardwareBuffer *> buffers) {
        static_assert(Vexa::X11::kDirectBuffers <= VEXA_WIRE_MAX_BUFFERS);
        width_ = int(width);
        height_ = int(height);
        vexa_stream_open(&stream_, std::getenv("VEXA_DRIVER_SOCKET"), VEXA_ROLE_SURFACE, FindDriver(window).id);
        for (uint32_t i = 0; i < buffers.size(); ++i) vexa_stream_add(&stream_, i, buffers[i], width_, height_, VEXA_TURNED);
        Log(stream_.fd < 0 ? "the app does not take the frames" : "frames go straight to the display, without the X server", "");
    }
    void Present(uint32_t index, uint32_t serial) {
        given_[index] = serial;
        vexa_stream_present(&stream_, index, width_, height_, VEXA_TURNED | VEXA_OPAQUE);
    }
    Vexa::X11::DirectPresenter::Frames Collect() {
        Vexa::X11::DirectPresenter::Frames free;
        vexa_stream_poll(&stream_, 0);
        for (uint32_t i = 0; i < std::size(given_); ++i)
            if (given_[i] && (stream_.fd < 0 || !stream_.buffers[i].shown)) free.emplace_back(i, *std::exchange(given_[i], std::nullopt));
        return free;
    }
    int Fd() const { return stream_.fd; }
    Clock::duration Timeout() const { return 100ms; }

private:
    vexa_stream stream_{};
    int width_ = 0, height_ = 0;
    std::optional<uint32_t> given_[Vexa::X11::kDirectBuffers]; // the serials of what the app has
};

// The buffers of one window at one size, and the worker that shows them.
class Chain {
    struct Buffer {
        AHardwareBuffer *memory = nullptr;
        uint32_t serial = 0;
        bool busy = false;
    };
    struct Job {
        uint32_t index;
        int fence;
    };
    static constexpr auto kSizeEvery = 200ms;
    template <class Call> auto Shown(Call call) { return std::visit(call, presenter_); }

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
        for (auto &buffer : buffers_)
            if (buffer.memory) AHardwareBuffer_release(buffer.memory);
        for (const auto &job : jobs_)
            if (job.fence >= 0) close(job.fence);
        if (wake_ >= 0) close(wake_);
    }

    bool Start() {
        std::vector<AHardwareBuffer *> all;
        for (auto &buffer : buffers_) {
            // Only RGBA: the compositor aborts on BGRA. Turned, because the display hardware is slow at it.
            AHardwareBuffer_Desc description{};
            description.width = height;
            description.height = width;
            description.layers = 1;
            description.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
            description.usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
            if (AHardwareBuffer_allocate(&description, &buffer.memory)) {
                buffer.memory = nullptr;
                Log("AHardwareBuffer allocation failed", "");
                return false;
            }
            all.push_back(buffer.memory);
        }
        if (IsDriver(window)) presenter_.emplace<DriverPresenter>();
        Shown([&](auto &p) { p.Use(window, width, height, std::move(all)); });
        wake_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (wake_ < 0) return false;
        currentWidth = width;
        currentHeight = height;
        worker_ = std::thread([this] { Work(); });
        return true;
    }

    AHardwareBuffer *Acquire() {
        std::unique_lock lock(mutex_);
        const auto deadline = Clock::now() + 2s;
        for (;;) {
            for (uint32_t i = 0; i < std::size(buffers_); ++i)
                if (!buffers_[i].busy) {
                    buffers_[i].busy = true;
                    drawing_ = i;
                    return buffers_[i].memory;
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
            if (!drawing_) {
                if (fence >= 0) close(fence);
                return false;
            }
            buffers_[*drawing_].serial = ++serial_;
            jobs_.push_back({*drawing_, fence});
            drawing_.reset();
        }
        Wake();
        return true;
    }

    // The window's size as the worker last saw it. 0: the window is gone.
    std::atomic<uint32_t> currentWidth{0}, currentHeight{0};

private:
    void Wake() { eventfd_write(wake_, 1); }

    void TakeBack() {
        const auto free = Shown([](auto &p) { return p.Collect(); });
        if (free.empty()) return;
        {
            std::lock_guard lock(mutex_);
            for (const auto &[index, serial] : free)
                if (buffers_[index].serial == serial) buffers_[index].busy = false;
        }
        freed_.notify_all();
    }
    void CheckSize() {
        if (IsDriver(window)) return; // Vexa_GlSize knows it
        const auto now = Clock::now();
        if (now < nextSize_) return;
        nextSize_ = now + kSizeEvery;
        uint32_t w = 0, h = 0;
        std::string error;
        if (!asking_ && !(asking_ = x_.Connect("", error))) return;
        if (!x_.GetWindowSize(window, w, h, error)) asking_ = false, w = h = 0;
        currentWidth = w;
        currentHeight = h;
    }

    void Work() {
        for (;;) {
            Job job{0, -1};
            bool have;
            {
                std::lock_guard lock(mutex_);
                if (stop_) return;
                have = !jobs_.empty();
                if (have) job = jobs_.front();
            }
            pollfd watched[3]{{wake_, POLLIN, 0}, {Shown([](auto &p) { return p.Fd(); }), POLLIN, 0}, {job.fence, POLLIN, 0}}; // poll ignores negative ones
            const bool ready = have && job.fence < 0;
            const auto left = std::min<Clock::duration>(Shown([](auto &p) { return p.Timeout(); }), 100ms);
            poll(watched, 3, ready ? 0 : int(std::chrono::ceil<std::chrono::milliseconds>(left).count()));
            eventfd_t ignored;
            eventfd_read(wake_, &ignored);
            if (ready || (have && watched[2].revents)) {
                if (job.fence >= 0) close(job.fence);
                uint32_t serial;
                {
                    std::lock_guard lock(mutex_);
                    jobs_.pop_front();
                    serial = buffers_[job.index].serial;
                }
                Shown([&](auto &p) { p.Present(job.index, serial); });
                Vexa_FrameShown();
            }
            TakeBack();
            CheckSize();
        }
    }

    std::variant<Vexa::X11::DirectPresenter, DriverPresenter> presenter_; // the worker's own
    Vexa::X11::Client x_;
    bool asking_ = false;
    Clock::time_point nextSize_{};
    int wake_ = -1;

    std::mutex mutex_; // for the rest
    std::condition_variable freed_;
    Buffer buffers_[Vexa::X11::kDirectBuffers];
    std::deque<Job> jobs_;
    std::optional<uint32_t> drawing_;
    uint32_t serial_ = 0;
    bool stop_ = false;
    std::thread worker_;
};

// What one GL context presents.
struct Presenter {
    std::unique_ptr<Chain> chain;
    Vexa::X11::Client connection;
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

uint32_t Vexa::X11::GlDriverWindow(uint64_t surface) {
    std::lock_guard lock(driverMutex);
    return kGlDriver + static_cast<uint32_t>(&AddDriver(surface) - driverSurfaces.data());
}
void Vexa::X11::SetGlDriverSize(uint64_t surface, uint32_t width, uint32_t height) {
    std::lock_guard lock(driverMutex);
    auto &known = AddDriver(surface);
    known.width = width;
    known.height = height;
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
    if (IsDriver(window)) {
        const auto surface = FindDriver(window);
        *width = surface.width;
        *height = surface.height;
        return *width && *height;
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
    *turned = 1;
    return chain->Acquire();
}

EXPORT int Vexa_GlPresent(void *handle, uint32_t window, int fence) {
    auto *p = static_cast<Presenter *>(handle);
    if (p && p->chain && p->chain->window == window) return p->chain->Present(fence);
    if (fence >= 0) close(fence);
    return 0;
}
