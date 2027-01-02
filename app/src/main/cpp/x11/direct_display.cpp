// The activity's side of direct_present.h: layers over the X server's view that show the games' own
// buffers. Android scales them in the display hardware when it can. One thread asks the X server where
// the games' windows are, what covers them, and where the pointer is, which gets a layer of its own.
#include "direct_present.h"
#include "x11_client.h"
#include "../winedrv/desktop_logic.h"
#include "../winedrv/pixels.h"

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <jni.h>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <string>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

using Vexa::X11::Area;
using Vexa::X11::DirectMessage;
using Vexa::X11::DirectType;
using Vexa::X11::kDirectMaxBuffers;
using Vexa::X11::Place;

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
template <class... T> void Log(const char *format, T... values) { __android_log_print(ANDROID_LOG_INFO, "VexaDirect", format, values...); }

// Newer than the oldest Android VEXA runs on.
template <class T> T Optional(const char *name) { return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name)); }
const auto setWithRelease = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, AHardwareBuffer *, int, void *, void (*)(void *, int))>("ASurfaceTransaction_setBufferWithRelease");
const auto setBackPressure = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, bool)>("ASurfaceTransaction_setEnableBackPressure");
const auto setPosition = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, int32_t, int32_t)>("ASurfaceTransaction_setPosition");
const auto setScale = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, float, float)>("ASurfaceTransaction_setScale");
const auto setTransform = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, int32_t)>("ASurfaceTransaction_setBufferTransform");
const auto setCrop = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, const ARect &)>("ASurfaceTransaction_setCrop");

struct Layer {
    ASurfaceControl *const control;
    explicit Layer(ASurfaceControl *owned) : control(owned) {}
    Layer(const Layer &) = delete;
    ~Layer() { ASurfaceControl_release(control); }
};
using LayerRef = std::shared_ptr<Layer>;

struct Transaction {
    ASurfaceTransaction *const raw = ASurfaceTransaction_create();
    Transaction() = default;
    Transaction(const Transaction &) = delete;
    ~Transaction() {
        ASurfaceTransaction_apply(raw);
        ASurfaceTransaction_delete(raw);
    }
};

// What Android's callback threads, which may outlive the session, and the watcher tell a session.
struct Mailbox {
    struct Freed {
        uint32_t serial;
        int fence;
    };
    std::mutex mutex;
    std::deque<Freed> freed;
    Place place;
    bool found = false; // the watcher has looked
    const int event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    ~Mailbox() {
        for (const auto &item : freed) if (item.fence >= 0) close(item.fence);
        if (event >= 0) close(event);
    }
    void Wake() { eventfd_write(event, 1); }
    void Free(uint32_t serial, int fence) {
        {
            std::lock_guard lock(mutex);
            freed.push_back({serial, fence});
        }
        Wake();
    }
};
struct Game {
    uint32_t window;
    std::weak_ptr<Mailbox> mailbox;
    bool showing = false;
};

// Where the X server's screen is on the phone's. Guards all below.
struct View {
    ANativeWindow *window = nullptr;
    ARect area{};
    float rate = 0;
    uint32_t generation = 0; // layers end with the surface they are on
    bool Ready() const { return window && area.right > area.left && area.bottom > area.top; }
};
std::mutex viewMutex;
View view;
std::map<uint64_t, Game> games;
uint64_t lastGame = 0; // also the order of the layers
constexpr int kPointerLevel = 1 << 30;

// Asks the X server, which has no events for most of this.
class Watcher {
    // Windows rarely move. The pointer is followed at the screen's pace while it moves; input wakes this.
    static constexpr auto kWindows = 100ms, kRest = 50ms, kActive = 300ms;
    const std::string socket;
    const int event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    std::atomic<bool> stopped{false};
    Vexa::X11::Client x;
    Vexa::X11::Pointer pointer;
    int screenWidth = 0, screenHeight = 0;
    LayerRef layer;
    uint32_t generation = 0;
    bool drawn = false;

    void HidePointer() {
        if (!layer) return;
        Transaction transaction;
        ASurfaceTransaction_reparent(transaction.raw, layer->control, nullptr);
        layer.reset();
        drawn = false;
    }
    // RGBA and turned, like the games' frames and for the same reasons.
    AHardwareBuffer *PointerPicture() const {
        const AHardwareBuffer_Desc wanted{uint32_t(pointer.height), uint32_t(pointer.width), 1, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
                                          AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY, 0, 0, 0};
        AHardwareBuffer *buffer = nullptr;
        if (AHardwareBuffer_allocate(&wanted, &buffer)) return nullptr;
        AHardwareBuffer_Desc got;
        AHardwareBuffer_describe(buffer, &got);
        void *memory = nullptr;
        if (AHardwareBuffer_lock(buffer, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, nullptr, &memory)) {
            AHardwareBuffer_release(buffer);
            return nullptr;
        }
        std::vector<uint32_t> rgba(pointer.pixels.size());
        for (size_t n = 0; n < rgba.size(); ++n) rgba[n] = vexa_swizzle(pointer.pixels[n]);
        Vexa::WineDrv::TurnPixels(static_cast<uint32_t *>(memory), int(got.stride), rgba.data(), pointer.width, pointer.height);
        AHardwareBuffer_unlock(buffer, nullptr);
        return buffer;
    }
    void ShowPointer(bool redraw) {
        ARect area;
        {
            std::lock_guard lock(viewMutex);
            if (layer && generation != view.generation) HidePointer();
            if (!view.Ready() || screenWidth < 1 || screenHeight < 1) return;
            if (!layer) {
                ASurfaceControl *control = ASurfaceControl_createFromWindow(view.window, "VEXA pointer");
                if (!control) return;
                layer = std::make_shared<Layer>(control);
                generation = view.generation;
            }
            area = view.area;
        }
        AHardwareBuffer *buffer = nullptr;
        if ((redraw || !drawn) && !(buffer = PointerPicture())) return;
        const float scaleX = float(area.right - area.left) / screenWidth, scaleY = float(area.bottom - area.top) / screenHeight;
        {
            Transaction transaction;
            if (buffer) {
                ASurfaceTransaction_setBuffer(transaction.raw, layer->control, buffer, -1);
                setTransform(transaction.raw, layer->control, ANATIVEWINDOW_TRANSFORM_ROTATE_270);
                ASurfaceTransaction_setBufferTransparency(transaction.raw, layer->control, ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
                ASurfaceTransaction_setZOrder(transaction.raw, layer->control, kPointerLevel);
                ASurfaceTransaction_setVisibility(transaction.raw, layer->control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
            }
            setPosition(transaction.raw, layer->control, area.left + int((pointer.x - pointer.hotX) * scaleX), area.top + int((pointer.y - pointer.hotY) * scaleY));
            setScale(transaction.raw, layer->control, scaleX, scaleY);
        }
        if (buffer) AHardwareBuffer_release(buffer); // the compositor holds what it shows
        drawn = true;
    }

    bool FindWindows(std::string &error) {
        std::vector<std::pair<uint32_t, std::shared_ptr<Mailbox>>> all;
        {
            std::lock_guard lock(viewMutex);
            for (const auto &[id, game] : games) if (auto mailbox = game.mailbox.lock()) all.emplace_back(game.window, std::move(mailbox));
        }
        for (const auto &[window, mailbox] : all) {
            Place place;
            if (!x.Find(window, place, error)) return false;
            if (place.screenWidth) screenWidth = place.screenWidth, screenHeight = place.screenHeight;
            std::lock_guard lock(mailbox->mutex);
            if (mailbox->found && mailbox->place == place) continue;
            mailbox->place = std::move(place);
            mailbox->found = true;
            mailbox->Wake();
        }
        return true;
    }

    void Work() {
        std::string error;
        bool connected = false;
        Clock::time_point activeUntil{}, nextWindows{};
        ARect placed{};
        while (!stopped) {
            bool any, showing = false;
            std::chrono::microseconds refresh;
            bool moved;
            {
                std::lock_guard lock(viewMutex);
                any = !games.empty();
                for (const auto &[id, game] : games) showing |= game.showing;
                refresh = std::chrono::microseconds(int(1000000 / (view.rate >= 30 ? view.rate : 60)));
                moved = generation != view.generation || std::memcmp(&placed, &view.area, sizeof placed);
                placed = view.area;
            }
            int wait = -1;
            if (any) {
                bool good = connected || (connected = x.Connect(socket, error));
                const auto now = Clock::now();
                const bool active = now < activeUntil;
                // A new game waits for its place: it woke this up.
                if (good && (now >= nextWindows || Fresh())) {
                    good = FindWindows(error);
                    nextWindows = now + (active ? kWindows / 3 : kWindows);
                }
                const auto before = std::tuple(pointer.x, pointer.y);
                const auto image = pointer.serial;
                if (good && showing) good = x.ReadPointer(pointer, error);
                if (!good) {
                    // The games stay where they were.
                    Log("the X server does not answer: %s", error.c_str());
                    x.Disconnect();
                    connected = false;
                    pointer = {};
                    HidePointer();
                    wait = 500;
                } else if (!showing) {
                    HidePointer();
                    wait = int(kRest.count());
                } else {
                    const bool changed = image != pointer.serial;
                    moved |= before != std::tuple(pointer.x, pointer.y);
                    if (!pointer.visible) HidePointer();
                    else if (moved || changed || !drawn) ShowPointer(changed);
                    if (pointer.visible && (moved || changed)) activeUntil = now + kActive;
                    wait = int(kRest.count());
                    if (pointer.visible && now < activeUntil) {
                        std::this_thread::sleep_for(refresh);
                        wait = 0;
                    }
                }
            } else HidePointer();
            pollfd woken{event, POLLIN, 0};
            if (poll(&woken, 1, wait) > 0 && pointer.visible) activeUntil = Clock::now() + kActive;
            eventfd_t ignored;
            eventfd_read(event, &ignored);
        }
        HidePointer();
    }
    static bool Fresh() {
        std::lock_guard lock(viewMutex);
        for (const auto &[id, game] : games)
            if (auto mailbox = game.mailbox.lock()) {
                std::lock_guard mail(mailbox->mutex);
                if (!mailbox->found) return true;
            }
        return false;
    }

public:
    explicit Watcher(std::string path) : socket(std::move(path)) {}
    Watcher(const Watcher &) = delete;
    ~Watcher() { if (event >= 0) close(event); }
    static std::shared_ptr<Watcher> Start(std::string path) {
        auto watcher = std::make_shared<Watcher>(std::move(path));
        std::thread([watcher] {
            pthread_setname_np(pthread_self(), "vexa-watcher");
            watcher->Work();
        }).detach();
        return watcher;
    }
    void Stop() {
        stopped = true;
        Wake();
    }
    void Wake() { eventfd_write(event, 1); }
};
std::mutex watcherMutex;
std::weak_ptr<Watcher> currentWatcher;

// The frames of one swapchain.
class Session {
    // The last picture stays until the window shows another one or goes, but not longer than this.
    static constexpr auto kLinger = 3s;
    struct Piece {
        LayerRef layer;
        Area crop;
        uint32_t serial = 0;
        bool filled = false;
    };
    struct Use {
        uint32_t index = 0;
        int count = 0; // the layers that show it, and this session for the last one
    };
    struct Waiting {
        uint32_t serial;
        int fence;
        Clock::time_point due;
    };
    int fd;
    const std::shared_ptr<Watcher> watcher;
    const std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    uint64_t id = 0;
    uint32_t window = 0;
    AHardwareBuffer *buffers[kDirectMaxBuffers]{};
    int width = 0, height = 0; // of a frame as the game drew it
    std::vector<Piece> pieces;
    uint32_t generation = 0;
    Place place;
    ARect placedArea{};
    bool moved = true; // the place changed since the layers were put there
    std::optional<uint32_t> held; // the serial of the last frame
    std::map<uint32_t, Use> uses;
    std::deque<Waiting> waiting;
    Clock::time_point lastUnseen{};

    bool Reply(DirectType type, uint32_t index, uint32_t serial = 0) {
        if (fd < 0) return true;
        DirectMessage message;
        message.type = type;
        message.index = index;
        message.serial = serial;
        return send(fd, &message, sizeof message, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof message);
    }

    bool Receive(const DirectMessage &message) {
        if (message.index >= kDirectMaxBuffers || buffers[message.index] || !message.window || (window && window != message.window)) return false;
        AHardwareBuffer *buffer = nullptr;
        if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &buffer) || !buffer) return false;
        buffers[message.index] = buffer;
        AHardwareBuffer_Desc got;
        AHardwareBuffer_describe(buffer, &got);
        // Android's compositor aborts on formats it cannot compose with the GPU, BGRA among them, and
        // the phone's whole interface goes down with it. Only the one every app uses gets there.
        if (got.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM || got.layers != 1 || !(got.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE)) {
            Log("refused a buffer of format %u usage 0x%llx", got.format, static_cast<unsigned long long>(got.usage));
            return false;
        }
        // The buffers are turned (quarter_turn.h).
        if (width && (width != int(got.height) || height != int(got.width))) return false;
        width = int(got.height);
        height = int(got.width);
        if (!window) {
            window = message.window;
            {
                std::lock_guard lock(viewMutex);
                id = ++lastGame;
                games[id] = {window, mailbox};
            }
            watcher->Wake();
        }
        return Reply(DirectType::Ready, message.index);
    }

    bool Drop(uint32_t serial) {
        const auto use = uses.find(serial);
        if (use == uses.end() || --use->second.count) return true;
        const uint32_t index = use->second.index;
        uses.erase(use);
        return Reply(DirectType::Release, index, serial);
    }

    bool Present(const DirectMessage &message) {
        if (message.index >= kDirectMaxBuffers || !buffers[message.index] || uses.count(message.serial)) return false;
        const auto before = std::exchange(held, message.serial);
        uses[message.serial] = {message.index, 1};
        const bool seen = Arrange();
        if (!before) return true;
        if (seen) return Drop(*before);
        // Nothing else slows an unseen game down.
        lastUnseen = std::max(Clock::now(), lastUnseen + 16ms);
        waiting.push_back({*before, -1, lastUnseen});
        return true;
    }

    /// Puts the last frame where the window can be seen. False when that is nowhere.
    bool Arrange() {
        ARect area{};
        float rate = 0;
        std::vector<Area> seen;
        bool showing;
        Transaction transaction;
        std::vector<std::pair<LayerRef, uint32_t>> before; // for Androids that do not tell about buffers
        const auto remove = [&](Piece &piece) {
            ASurfaceTransaction_reparent(transaction.raw, piece.layer->control, nullptr);
            if (piece.filled && !setWithRelease) before.emplace_back(nullptr, piece.serial);
        };
        {
            std::lock_guard lock(viewMutex);
            if (generation != view.generation) {
                for (auto &piece : pieces) remove(piece);
                pieces.clear();
                generation = view.generation;
            }
            if (view.Ready() && held && place.screenWidth > 0 && place.screenHeight > 0 && !place.window.Empty()) seen = place.seen;
            area = view.area;
            rate = view.rate;
            while (pieces.size() > seen.size()) {
                remove(pieces.back());
                pieces.pop_back();
            }
            while (pieces.size() < seen.size()) {
                ASurfaceControl *control = ASurfaceControl_createFromWindow(view.window, "VEXA game");
                if (!control) {
                    seen.resize(pieces.size());
                    break;
                }
                pieces.push_back({std::make_shared<Layer>(control), {}, 0, false});
                ASurfaceTransaction_setZOrder(transaction.raw, control, int(id % kPointerLevel));
                ASurfaceTransaction_setVisibility(transaction.raw, control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
                if (rate > 0) ASurfaceTransaction_setFrameRate(transaction.raw, control, rate, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
                // One frame per refresh, in order, as the game's FIFO swapchain promises.
                if (setBackPressure) setBackPressure(transaction.raw, control, true);
            }
            auto &game = games[id];
            showing = !pieces.empty();
            if (game.showing != showing) {
                game.showing = showing;
                watcher->Wake();
                // An older swapchain of this window may still linger.
                for (auto &[other, older] : games)
                    if (other < id && older.window == window) if (auto box = older.mailbox.lock()) box->Wake();
            }
        }
        const float screenX = place.screenWidth > 0 ? float(area.right - area.left) / place.screenWidth : 1, screenY = place.screenHeight > 0 ? float(area.bottom - area.top) / place.screenHeight : 1;
        const float frameX = float(place.window.right - place.window.left) / width, frameY = float(place.window.bottom - place.window.top) / height;
        for (size_t n = 0; n < pieces.size(); ++n) {
            Piece &piece = pieces[n];
            ASurfaceControl *control = piece.layer->control;
            // In pixels of the frame.
            const Area part = seen[n].Shifted(-place.window.left, -place.window.top);
            const Area crop{int(std::floor(part.left / frameX)), int(std::floor(part.top / frameY)), int(std::ceil(part.right / frameX)), int(std::ceil(part.bottom / frameY))};
            if (!piece.filled || !(crop == piece.crop) || moved) {
                setTransform(transaction.raw, control, ANATIVEWINDOW_TRANSFORM_ROTATE_270);
                setPosition(transaction.raw, control, area.left + int(std::lround(place.window.left * screenX)), area.top + int(std::lround(place.window.top * screenY)));
                setScale(transaction.raw, control, frameX * screenX, frameY * screenY);
                if (setCrop) setCrop(transaction.raw, control, ARect{crop.left, crop.top, crop.right, crop.bottom});
                piece.crop = crop;
            }
            if (piece.filled && piece.serial == *held) continue;
            AHardwareBuffer *buffer = buffers[uses[*held].index];
            ++uses[*held].count;
            ASurfaceTransaction_setBufferTransparency(transaction.raw, control, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
            if (setWithRelease) {
                // Without the layer: it would keep itself, and so its last buffer, alive.
                setWithRelease(transaction.raw, control, buffer, -1, new std::pair(mailbox, *held), [](void *context, int fence) {
                    const std::unique_ptr<std::pair<std::shared_ptr<Mailbox>, uint32_t>> done(static_cast<std::pair<std::shared_ptr<Mailbox>, uint32_t> *>(context));
                    done->first->Free(done->second, fence);
                });
            } else {
                ASurfaceTransaction_setBuffer(transaction.raw, control, buffer, -1);
                if (piece.filled) before.emplace_back(piece.layer, piece.serial);
            }
            piece.serial = *held;
            piece.filled = true;
        }
        moved = false;
        if (!before.empty()) {
            // The buffers before these are free once these are on the screen.
            struct Done {
                std::shared_ptr<Mailbox> mailbox;
                std::vector<std::pair<LayerRef, uint32_t>> before;
            };
            ASurfaceTransaction_setOnComplete(transaction.raw, new Done{mailbox, std::move(before)}, [](void *context, ASurfaceTransactionStats *stats) {
                const std::unique_ptr<Done> done(static_cast<Done *>(context));
                for (const auto &[layer, serial] : done->before)
                    done->mailbox->Free(serial, layer ? ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, layer->control) : -1);
            });
        }
        return showing;
    }

    bool PassOn() {
        const auto now = Clock::now();
        for (auto item = waiting.begin(); item != waiting.end();) {
            pollfd fence{item->fence, POLLIN, 0};
            if (item->due > now || (item->fence >= 0 && poll(&fence, 1, 0) == 0)) {
                ++item;
                continue;
            }
            if (item->fence >= 0) close(item->fence);
            const uint32_t serial = item->serial;
            item = waiting.erase(item);
            if (!Drop(serial)) return false;
        }
        return true;
    }

    /// Whether a newer swapchain shows the window.
    bool Replaced() const {
        std::lock_guard lock(viewMutex);
        for (const auto &[other, game] : games) if (other > id && game.window == window && game.showing) return true;
        return false;
    }

public:
    Session(int descriptor, std::shared_ptr<Watcher> w) : fd(descriptor), watcher(std::move(w)) {}
    ~Session() {
        {
            Transaction transaction;
            for (auto &piece : pieces) ASurfaceTransaction_reparent(transaction.raw, piece.layer->control, nullptr);
        }
        {
            std::lock_guard lock(viewMutex);
            games.erase(id);
        }
        watcher->Wake();
        for (const auto &item : waiting) if (item.fence >= 0) close(item.fence);
        for (auto *buffer : buffers) if (buffer) AHardwareBuffer_release(buffer);
        if (fd >= 0) close(fd);
    }

    void Run() {
        if (mailbox->event < 0 || !setPosition || !setScale || !setTransform) return;
        std::optional<Clock::time_point> end;
        const auto finish = [&] {
            close(fd);
            fd = -1;
            end = Clock::now() + kLinger;
        };
        for (;;) {
            if (end && (Clock::now() >= *end || pieces.empty() || Replaced())) return;
            std::vector<pollfd> watched{{fd, POLLIN, 0}, {mailbox->event, POLLIN, 0}}; // poll ignores a negative descriptor
            auto until = end.value_or(Clock::now() + 1h);
            for (const auto &item : waiting) {
                if (item.fence >= 0) watched.push_back({item.fence, POLLIN, 0});
                else until = std::min(until, item.due);
            }
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count();
            if (poll(watched.data(), watched.size(), int(std::max<int64_t>(left, 0))) < 0 && errno != EINTR) return;
            bool arrange = false;
            if (watched[1].revents) {
                eventfd_t ignored;
                eventfd_read(mailbox->event, &ignored);
                std::lock_guard lock(mailbox->mutex);
                for (const auto &item : mailbox->freed) waiting.push_back({item.serial, item.fence, {}});
                mailbox->freed.clear();
                if (!(place == mailbox->place)) place = mailbox->place, arrange = true;
            }
            {
                std::lock_guard lock(viewMutex);
                arrange |= generation != view.generation || std::memcmp(&placedArea, &view.area, sizeof placedArea);
                placedArea = view.area;
            }
            if (arrange && window) {
                moved = true;
                if (Arrange() && !place.seen.empty())
                    Log("window %x: %dx%d frames at %d,%d-%d,%d of %dx%d, %zu part(s)", window, width, height, place.window.left, place.window.top,
                        place.window.right, place.window.bottom, place.screenWidth, place.screenHeight, place.seen.size());
            }
            if (!PassOn()) {
                finish();
                continue;
            }
            if (fd < 0 || !watched[0].revents) continue;
            DirectMessage message;
            bool good = recv(fd, &message, sizeof message, MSG_WAITALL) == static_cast<ssize_t>(sizeof message) && message.magic == DirectMessage::kMagic;
            if (good) good = message.type == DirectType::Buffer ? Receive(message) : message.type == DirectType::Present && Present(message);
            if (!good) finish();
        }
    }
};

void Serve(int listener, std::shared_ptr<Watcher> watcher) {
    for (;;) {
        const int client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            Log("the direct display stopped: %s", std::strerror(errno));
            break;
        }
        ucred peer{};
        socklen_t size = sizeof peer;
        if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != getuid()) {
            close(client);
            continue;
        }
        // A game that stops in the middle of a record must not hold its session forever.
        const timeval limit{2, 0};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
        std::thread([client, watcher] {
            pthread_setname_np(pthread_self(), "vexa-direct");
            Session(client, watcher).Run();
        }).detach();
    }
    close(listener);
    watcher->Stop();
}
} // namespace

extern "C" JNIEXPORT jint JNICALL Java_com_critical_vexaemulator_x11_DirectDisplay_nativeListen(JNIEnv *env, jobject, jstring socketPath) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const char *path = env->GetStringUTFChars(socketPath, nullptr);
    if (!path) return -1;
    const bool fits = std::strlen(path) < sizeof address.sun_path;
    if (fits) std::strcpy(address.sun_path, path);
    env->ReleaseStringUTFChars(socketPath, path);
    if (!fits) return -1;
    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0) return -1;
    unlink(address.sun_path);
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof address) || listen(listener, 4)) {
        Log("no direct display: %s", std::strerror(errno));
        close(listener);
        return -1;
    }
    // The X server's own socket has the same name without the ending.
    std::string server = address.sun_path;
    server.resize(server.rfind('.'));
    auto watcher = Watcher::Start(std::move(server));
    {
        std::lock_guard lock(watcherMutex);
        currentWatcher = watcher;
    }
    std::thread(Serve, listener, std::move(watcher)).detach();
    return listener;
}

// Input is on its way to the X server.
extern "C" JNIEXPORT void JNICALL Java_com_critical_vexaemulator_x11_DirectDisplay_nativePointerMoved(JNIEnv *, jobject) {
    std::lock_guard lock(watcherMutex);
    if (auto watcher = currentWatcher.lock()) watcher->Wake();
}

// Ends the accept loop, which closes the listener.
extern "C" JNIEXPORT void JNICALL Java_com_critical_vexaemulator_x11_DirectDisplay_nativeStop(JNIEnv *, jobject, jint listener) {
    shutdown(listener, SHUT_RDWR);
}

extern "C" JNIEXPORT void JNICALL Java_com_critical_vexaemulator_x11_DirectDisplay_nativeSetView(JNIEnv *env, jobject, jobject surface, jint left, jint top, jint right, jint bottom, jfloat rate) {
    ANativeWindow *window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    std::lock_guard lock(viewMutex);
    view.area = {left, top, right, bottom};
    view.rate = rate;
    if (window == view.window) {
        if (window) ANativeWindow_release(window);
    } else {
        if (view.window) ANativeWindow_release(view.window);
        view.window = window;
        ++view.generation;
    }
    for (auto &[id, game] : games) if (auto mailbox = game.mailbox.lock()) mailbox->Wake();
}
