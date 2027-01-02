// The app's side of winevexa.drv (protocol.h): shows the windows of a Windows session without an X
// server. Every top-level window is a layer of Android's compositor and a game's picture is a layer
// inside its window, so nothing is drawn a second time. Wine does all window management itself.
#include "desktop_logic.h"
#include "keys.h"
#include "modes.h"
#include "wire_io.h"

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <map>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/eventfd.h>
#include <sys/types.h>
#include <thread>

using namespace Vexa::WineDrv;

namespace {
template <class... T> void Log(const char *format, T... values) { __android_log_print(ANDROID_LOG_INFO, "VexaDesktop", format, values...); }

// Newer than the oldest Android VEXA runs on. Without the first three (Android 12) the X server stays.
template <class T> T Optional(const char *name) { return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name)); }
const auto setPosition = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, int32_t, int32_t)>("ASurfaceTransaction_setPosition");
const auto setScale = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, float, float)>("ASurfaceTransaction_setScale");
const auto setCrop = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, const ARect &)>("ASurfaceTransaction_setCrop");
const auto setTransform = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, int32_t)>("ASurfaceTransaction_setBufferTransform");
const auto setBackPressure = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, bool)>("ASurfaceTransaction_setEnableBackPressure");
const auto setWithRelease = Optional<void (*)(ASurfaceTransaction *, ASurfaceControl *, AHardwareBuffer *, int, void *, void (*)(void *, int))>("ASurfaceTransaction_setBufferWithRelease");
bool Supported() { return setPosition && setScale && setCrop && setTransform; }

struct Freed {
    uint32_t index, serial;
    int fence;
};
// Buffers Android has finished with. Written by its callback threads, which may outlive the connection.
struct Mailbox {
    std::mutex mutex;
    std::deque<Freed> freed;
    const int event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    ~Mailbox() {
        for (const auto &item : freed) if (item.fence >= 0) close(item.fence);
        if (event >= 0) close(event);
    }
    void Push(Freed item) {
        {
            std::lock_guard lock(mutex);
            freed.push_back(item);
        }
        eventfd_write(event, 1);
    }
};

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
    void Show(const LayerRef &layer, bool visible) {
        ASurfaceTransaction_setVisibility(raw, layer->control, visible ? ASURFACE_TRANSACTION_VISIBILITY_SHOW : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    }
    /// A layer without handles stays on the screen for as long as its parent does.
    void Remove(LayerRef &layer) {
        if (layer) ASurfaceTransaction_reparent(raw, layer->control, nullptr);
        layer.reset();
    }
};

struct Buffer {
    AHardwareBuffer *const raw;
    const int width, height; // of the picture, before it was turned
    const bool turned;
    Buffer(AHardwareBuffer *owned, int w, int h, bool t) : raw(owned), width(w), height(h), turned(t) {}
    Buffer(const Buffer &) = delete;
    ~Buffer() { AHardwareBuffer_release(raw); }
};

struct Picture {
    std::shared_ptr<Buffer> buffer;
    std::shared_ptr<Mailbox> mailbox; // who wants to know when it is free; null for the cursor
    uint32_t index = 0, serial = 0;
    bool opaque = false;
};

struct Released {
    Picture picture;
    LayerRef layer;
};

/// One layer and the picture in it. The picture outlives the layer, which ends with the view.
struct Pane {
    LayerRef layer;
    Picture picture;
    Box area; // in the parent, where the picture is stretched to

    void Create(Transaction &transaction, const Layer &parent, const char *name, int level, float rate) {
        ASurfaceControl *control = ASurfaceControl_create(parent.control, name);
        if (!control) return;
        layer = std::make_shared<Layer>(control);
        ASurfaceTransaction_setZOrder(transaction.raw, control, level);
        transaction.Show(layer, true);
        if (rate > 0) {
            ASurfaceTransaction_setFrameRate(transaction.raw, control, rate, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
            // One frame per refresh, in order, as a FIFO swapchain promises.
            if (setBackPressure) setBackPressure(transaction.raw, control, true);
        }
        if (picture.buffer) Attach(transaction, nullptr);
        Arrange(transaction);
    }

    void Arrange(Transaction &transaction) {
        if (!layer || !picture.buffer) return;
        // The scale applies to the buffer as it is stored, so a turned one has the sides exchanged.
        const Buffer &buffer = *picture.buffer;
        setTransform(transaction.raw, layer->control, buffer.turned ? ANATIVEWINDOW_TRANSFORM_ROTATE_270 : ANATIVEWINDOW_TRANSFORM_IDENTITY);
        setPosition(transaction.raw, layer->control, area.left, area.top);
        setScale(transaction.raw, layer->control, float(area.right - area.left) / buffer.width, float(area.bottom - area.top) / buffer.height);
    }

    /// Shows `next`; whatever was there before is given back.
    void Show(Transaction &transaction, Picture next) {
        const Picture before = std::exchange(picture, std::move(next));
        if (layer) Attach(transaction, &before);
        else if (before.mailbox) before.mailbox->Push({before.index, before.serial, -1});
    }

private:
    void Attach(Transaction &transaction, const Picture *before) {
        ASurfaceControl *control = layer->control;
        ASurfaceTransaction_setBufferTransparency(transaction.raw, control, picture.opaque ? ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE : ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
        if (setWithRelease && picture.mailbox) {
            // Without the layer: it would keep itself, and so its last buffer, alive.
            setWithRelease(transaction.raw, control, picture.buffer->raw, -1, new Released{picture, nullptr}, [](void *context, int fence) {
                const std::unique_ptr<Released> released(static_cast<Released *>(context));
                released->picture.mailbox->Push({released->picture.index, released->picture.serial, fence});
            });
            return;
        }
        // The buffer before this one is free once this one is on the screen.
        ASurfaceTransaction_setBuffer(transaction.raw, control, picture.buffer->raw, -1);
        if (before && before->mailbox)
            ASurfaceTransaction_setOnComplete(transaction.raw, new Released{*before, layer}, [](void *context, ASurfaceTransactionStats *stats) {
                const std::unique_ptr<Released> released(static_cast<Released *>(context));
                const Picture &done = released->picture;
                done.mailbox->Push({done.index, done.serial, ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, released->layer->control)});
            });
    }
};

/// A Wine process.
struct Control {
    const int fd;
    const int pid;
    std::mutex sending;
    Control(int descriptor, int process) : fd(descriptor), pid(process) {}
    /// Input must not hold up the app: `mayDrop` leaves the record out when the process does not read.
    void Send(vexa_wire record, bool mayDrop = false, const std::string &payload = {}) {
        std::lock_guard lock(sending);
        if (mayDrop) {
            pollfd ready{fd, POLLOUT, 0};
            if (poll(&ready, 1, 0) != 1 || !(ready.revents & POLLOUT)) return;
        }
        // A half-sent record cannot be repaired; the process sees the end and goes on without input.
        if (!vexa_wire_send(fd, &record, payload.data(), uint32_t(payload.size()))) shutdown(fd, SHUT_RDWR);
    }
};
using ControlRef = std::shared_ptr<Control>;

struct Window {
    const Control *owner = nullptr;
    Box place;
    bool visible = false;
    LayerRef layer; // has no picture itself and cuts off everything in it at the window's edge
    Pane content;
};
struct Surface {
    const Control *owner = nullptr;
    uint32_t window = 0;
    bool visible = false;
    Pane content;
};
struct CursorImage {
    const Control *owner;
    std::shared_ptr<Buffer> buffer;
    int hotX, hotY;
};

constexpr int kCursorLevel = 1 << 20;

class Desktop {
public:
    std::mutex mutex; // for everything below

    void SetView(ANativeWindow *window, int width, int height, float rate, bool stretch) {
        std::lock_guard lock(mutex);
        refreshRate_ = rate;
        if (window != view_) {
            if (view_) ANativeWindow_release(view_);
            view_ = window;
            DropLayers();
        } else if (window) ANativeWindow_release(window);
        viewWidth_ = width;
        viewHeight_ = height;
        stretch_ = stretch;
        Arrange();
    }

    /// A new session: nothing of the last one may stay, its processes are cut off.
    void Reset(vexa_mode mode) {
        std::lock_guard lock(mutex);
        for (const auto &control : controls_) shutdown(control->fd, SHUT_RDWR);
        controls_.clear();
        clipboard_.reset();
        DropLayers();
        windows_.clear();
        surfaces_.clear();
        images_.clear();
        cursor_ = {};
        stack_.Clear();
        mode_ = mode;
        pointer_ = {};
        pointer_.Screen(mode.width, mode.height);
        Arrange();
    }

    void Join(const ControlRef &control) {
        std::lock_guard lock(mutex);
        controls_.push_back(control);
        control->Send(ModeRecord());
    }

    void Leave(const ControlRef &control) {
        std::lock_guard lock(mutex);
        std::erase(controls_, control);
        if (clipboard_ == control) clipboard_.reset();
        {
            Transaction transaction;
            for (auto item = surfaces_.begin(); item != surfaces_.end();)
                if (item->second.owner == control.get()) {
                    transaction.Remove(item->second.content.layer);
                    item = surfaces_.erase(item);
                } else ++item;
            for (auto item = windows_.begin(); item != windows_.end();)
                if (item->second.owner == control.get()) {
                    Close(transaction, item->first, item->second);
                    item = windows_.erase(item);
                } else ++item;
        }
        std::erase_if(images_, [&](const auto &item) { return item.second.owner == control.get(); });
        if (clipOwner_ == control.get()) {
            clipOwner_ = nullptr;
            pointer_.Clip({});
        }
        Arrange();
    }

    /// Any process can pass input on, Windows itself finds the window. Always the oldest, the one that owns
    /// the desktop, so that nothing overtakes anything.
    ControlRef Input() const { return controls_.empty() ? nullptr : controls_.front(); }
    Pointer &Cursor() { return pointer_; }
    Placement Place() const { return Placement::Fit(mode_.width, mode_.height, viewWidth_, viewHeight_, stretch_); }

    void MoveCursor() {
        if (!cursor_.layer) return;
        Transaction transaction;
        ArrangeCursor(transaction);
    }

    /// Everything a process says over its control connection, except for clipboard text.
    void Handle(const ControlRef &from, const vexa_wire &m, const std::vector<uint32_t> &payload) {
        std::vector<ControlRef> tell;
        vexa_wire mode;
        {
            std::lock_guard lock(mutex);
            switch (m.type) {
            case VEXA_MODE:
                if (m.mode.width == mode_.width && m.mode.height == mode_.height && m.mode.rate == mode_.rate) return;
                mode_ = {m.mode.width, m.mode.height, m.mode.rate};
                Log("the Windows screen is %dx%d at %d Hz", mode_.width, mode_.height, mode_.rate);
                pointer_.Screen(mode_.width, mode_.height);
                tell = controls_;
                mode = ModeRecord();
                break;
            case VEXA_WINDOW: {
                Window &window = windows_[uint32_t(m.id)];
                window.owner = from.get();
                window.place = {m.window.x, m.window.y, m.window.x + m.window.width, m.window.y + m.window.height};
                window.visible = m.window.flags & VEXA_VISIBLE && !window.place.Empty();
                // It gets a new surface when it is shown again, and would show the old content until then.
                if (!window.visible) Clear(window.content);
                break;
            }
            case VEXA_WINDOW_GONE: {
                const auto found = windows_.find(uint32_t(m.id));
                if (found == windows_.end() || found->second.owner != from.get()) return;
                Transaction transaction;
                Close(transaction, found->first, found->second);
                windows_.erase(found);
                return;
            }
            case VEXA_ORDER: stack_.Set(payload, m.id); break;
            case VEXA_SURFACE: {
                Surface &surface = surfaces_[m.id];
                surface.owner = from.get();
                surface.visible = m.surface.flags & VEXA_VISIBLE && m.surface.width > 0 && m.surface.height > 0;
                surface.content.area = {m.surface.x, m.surface.y, m.surface.x + m.surface.width, m.surface.y + m.surface.height};
                if (surface.window != m.surface.window) {
                    Transaction transaction;
                    transaction.Remove(surface.content.layer);
                    surface.window = m.surface.window;
                }
                break;
            }
            case VEXA_SURFACE_GONE: {
                const auto found = surfaces_.find(m.id);
                if (found == surfaces_.end()) return;
                Transaction transaction;
                transaction.Remove(found->second.content.layer);
                surfaces_.erase(found);
                return;
            }
            case VEXA_CURSOR_IMAGE: AddImage(from, m, payload); break;
            case VEXA_CURSOR_GONE: images_.erase(m.id); break;
            case VEXA_CURSOR: {
                const auto image = images_.find(m.id);
                const bool shown = m.id && image != images_.end();
                pointer_.Show(shown, m.cursor.x, m.cursor.y);
                if (!shown) cursor_.picture = {};
                else if (cursor_.picture.buffer != image->second.buffer) {
                    cursor_.picture = {image->second.buffer, nullptr, 0, 0, false};
                    hotX_ = image->second.hotX;
                    hotY_ = image->second.hotY;
                    cursorChanged_ = true;
                }
                break;
            }
            case VEXA_CURSOR_POSITION:
                pointer_.Warp(m.cursor.x, m.cursor.y);
                MoveCursor();
                return;
            case VEXA_CLIP:
                clipOwner_ = m.clip.active ? from.get() : nullptr;
                pointer_.Clip(m.clip.active ? std::optional(Box{m.clip.left, m.clip.top, m.clip.right, m.clip.bottom}) : std::nullopt);
                MoveCursor();
                return;
            case VEXA_CLIPBOARD_OWNER:
                clipboard_ = from;
                if (!text_.empty()) from->Send(vexa_wire_make(VEXA_CLIPBOARD, 0), false, text_);
                return;
            default: return;
            }
            Arrange();
        }
        for (const auto &control : tell) control->Send(mode);
    }

    void Present(int role, uint64_t id, Picture picture) {
        std::lock_guard lock(mutex);
        // The pixels have a connection of their own and may be faster than the window.
        Pane &pane = role == VEXA_ROLE_WINDOW ? windows_[uint32_t(id)].content : surfaces_[id].content;
        const auto *now = picture.buffer.get(), *before = pane.picture.buffer.get();
        const bool resized = !before || now->width != before->width || now->height != before->height || now->turned != before->turned;
        if (role == VEXA_ROLE_WINDOW) pane.area = {0, 0, now->width, now->height};
        const bool fresh = !pane.layer;
        {
            Transaction transaction;
            pane.Show(transaction, std::move(picture));
            if (!fresh && resized) pane.Arrange(transaction);
        }
        if (fresh) Arrange();
    }

    /// The pixels' connection ended. The last picture stays for as long as what it belongs to, unless that is gone.
    void Forget(int role, uint64_t id) {
        std::lock_guard lock(mutex);
        if (role == VEXA_ROLE_WINDOW) {
            if (const auto found = windows_.find(uint32_t(id)); found != windows_.end() && !found->second.owner) windows_.erase(found);
        } else if (const auto found = surfaces_.find(id); found != surfaces_.end() && !found->second.owner) surfaces_.erase(found);
    }

    void SetClipboard(std::string text) {
        ControlRef owner;
        {
            std::lock_guard lock(mutex);
            text_ = text;
            owner = clipboard_;
        }
        if (owner) owner->Send(vexa_wire_make(VEXA_CLIPBOARD, 0), false, text);
    }

private:
    vexa_wire ModeRecord() const {
        vexa_wire m = vexa_wire_make(VEXA_MODE, uint64_t(std::lround(refreshRate_)));
        m.mode.width = mode_.width;
        m.mode.height = mode_.height;
        m.mode.rate = mode_.rate;
        return m;
    }

    static void Clear(Pane &pane) {
        if (!pane.picture.buffer) return;
        Transaction transaction;
        transaction.Remove(pane.layer);
        if (const Picture &p = pane.picture; p.mailbox) p.mailbox->Push({p.index, p.serial, -1});
        pane.picture = {};
    }

    void Close(Transaction &transaction, uint32_t handle, Window &window) {
        // A game's picture of another process may still be inside.
        for (auto &[id, surface] : surfaces_) if (surface.window == handle) transaction.Remove(surface.content.layer);
        transaction.Remove(window.content.layer);
        transaction.Remove(window.layer);
    }

    void DropLayers() {
        Transaction transaction;
        for (auto &[id, surface] : surfaces_) transaction.Remove(surface.content.layer);
        for (auto &[handle, window] : windows_) {
            transaction.Remove(window.content.layer);
            transaction.Remove(window.layer);
        }
        transaction.Remove(cursor_.layer);
        transaction.Remove(backdrop_);
        transaction.Remove(screen_);
    }

    /// Brings all layers in line with what is known. Creates the ones that are missing.
    void Arrange() {
        if (!view_ || viewWidth_ <= 0 || viewHeight_ <= 0) return;
        Transaction transaction;
        if (!screen_) {
            ASurfaceControl *control = ASurfaceControl_createFromWindow(view_, "VEXA desktop");
            if (!control) return;
            screen_ = std::make_shared<Layer>(control);
            transaction.Show(screen_, true);
            ASurfaceTransaction_setZOrder(transaction.raw, control, 1);
            if (ASurfaceControl *color = ASurfaceControl_create(control, "VEXA backdrop")) {
                backdrop_ = std::make_shared<Layer>(color);
                ASurfaceTransaction_setColor(transaction.raw, color, 0, 0, 0, 1, ADATASPACE_SRGB);
                ASurfaceTransaction_setZOrder(transaction.raw, color, 0);
                transaction.Show(backdrop_, true);
            }
        }
        const Placement place = Place();
        const ARect all{0, 0, mode_.width, mode_.height};
        setPosition(transaction.raw, screen_->control, place.left, place.top);
        setScale(transaction.raw, screen_->control, float(place.scaleX), float(place.scaleY));
        setCrop(transaction.raw, screen_->control, all);
        if (backdrop_) setCrop(transaction.raw, backdrop_->control, all);

        for (auto &[handle, window] : windows_) {
            if (!window.layer) {
                if (!window.visible) continue;
                ASurfaceControl *control = ASurfaceControl_create(screen_->control, "VEXA window");
                if (!control) continue;
                window.layer = std::make_shared<Layer>(control);
            }
            const Box &at = window.place;
            transaction.Show(window.layer, window.visible);
            ASurfaceTransaction_setZOrder(transaction.raw, window.layer->control, stack_.Level(handle));
            setPosition(transaction.raw, window.layer->control, at.left, at.top);
            setCrop(transaction.raw, window.layer->control, ARect{0, 0, at.right - at.left, at.bottom - at.top});
            if (!window.content.layer && window.content.picture.buffer) window.content.Create(transaction, *window.layer, "VEXA window content", 1, 0);
        }
        for (auto &[id, surface] : surfaces_) {
            Pane &content = surface.content;
            const auto window = windows_.find(surface.window);
            if (window == windows_.end() || !window->second.layer || !content.picture.buffer) continue;
            if (!content.layer) {
                content.Create(transaction, *window->second.layer, "VEXA game", 2, refreshRate_);
                if (content.layer) Log("showing %dx%d at %d,%d-%d,%d of window %x", content.picture.buffer->width, content.picture.buffer->height,
                                       content.area.left, content.area.top, content.area.right, content.area.bottom, surface.window);
            } else content.Arrange(transaction);
            if (content.layer) transaction.Show(content.layer, surface.visible);
        }
        ArrangeCursor(transaction);
    }

    void ArrangeCursor(Transaction &transaction) {
        if (!screen_) return;
        if (!cursor_.picture.buffer) {
            if (cursor_.layer) transaction.Show(cursor_.layer, false);
            return;
        }
        const int left = pointer_.X() - hotX_, top = pointer_.Y() - hotY_;
        cursor_.area = {left, top, left + cursor_.picture.buffer->width, top + cursor_.picture.buffer->height};
        if (!cursor_.layer) cursor_.Create(transaction, *screen_, "VEXA cursor", kCursorLevel, 0);
        else {
            if (cursorChanged_) cursor_.Show(transaction, cursor_.picture);
            cursor_.Arrange(transaction);
            transaction.Show(cursor_.layer, true);
        }
        cursorChanged_ = false;
    }

    void AddImage(const ControlRef &from, const vexa_wire &m, const std::vector<uint32_t> &pixels) {
        // Turned like the games' frames: the display hardware is slow at turning any layer at all.
        const AHardwareBuffer_Desc wanted{uint32_t(m.image.height), uint32_t(m.image.width), 1, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
                                          AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY, 0, 0, 0};
        AHardwareBuffer *raw = nullptr;
        if (AHardwareBuffer_allocate(&wanted, &raw)) return;
        auto buffer = std::make_shared<Buffer>(raw, m.image.width, m.image.height, true);
        AHardwareBuffer_Desc got;
        AHardwareBuffer_describe(raw, &got);
        void *memory = nullptr;
        if (AHardwareBuffer_lock(raw, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, nullptr, &memory)) return;
        TurnPixels(static_cast<uint32_t *>(memory), int(got.stride), pixels.data(), m.image.width, m.image.height);
        AHardwareBuffer_unlock(raw, nullptr);
        images_[m.id] = {from.get(), std::move(buffer), m.image.hot_x, m.image.hot_y};
    }

    ANativeWindow *view_ = nullptr;
    int viewWidth_ = 0, viewHeight_ = 0;
    float refreshRate_ = 60;
    bool stretch_ = false;
    vexa_mode mode_{1280, 720, 60};
    LayerRef screen_, backdrop_;
    std::vector<ControlRef> controls_; // oldest first
    ControlRef clipboard_;
    std::string text_; // the phone's clipboard
    std::map<uint32_t, Window> windows_;
    std::map<uint64_t, Surface> surfaces_;
    std::map<uint64_t, CursorImage> images_;
    Stack stack_;
    Pointer pointer_;
    const Control *clipOwner_ = nullptr;
    Pane cursor_;
    int hotX_ = 0, hotY_ = 0;
    bool cursorChanged_ = false;
};

// Never destroyed: Android's callbacks and the connections' threads may still use it at exit.
Desktop &desktop = *new Desktop;
JavaVM *machine = nullptr;
jobject listener = nullptr; // the WineDisplay that gets clipboard text
jmethodID onClipboard = nullptr;
std::mutex listenerMutex;

void TellClipboard(const std::string &text) {
    JNIEnv *env = nullptr;
    if (!machine || machine->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
    {
        std::lock_guard lock(listenerMutex);
        // As bytes: NewStringUTF wants Java's own kind of UTF-8.
        if (jbyteArray bytes = listener ? env->NewByteArray(jsize(text.size())) : nullptr) {
            env->SetByteArrayRegion(bytes, 0, jsize(text.size()), reinterpret_cast<const jbyte *>(text.data()));
            env->CallVoidMethod(listener, onClipboard, bytes);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    machine->DetachCurrentThread();
}

void ServeControl(int fd, int pid) {
    const auto control = std::make_shared<Control>(fd, pid);
    desktop.Join(control);
    vexa_wire m;
    std::vector<uint32_t> payload;
    while (vexa_wire_receive(fd, &m)) {
        payload.assign((m.payload + 3) / 4, 0);
        if (m.payload && !vexa_wire_read(fd, payload.data(), m.payload)) break;
        if (m.type == VEXA_CLIPBOARD) TellClipboard({reinterpret_cast<const char *>(payload.data()), m.payload});
        else desktop.Handle(control, m, payload);
    }
    desktop.Leave(control);
    // Others may be about to send on it; closing the number only now keeps them off a new connection.
    std::lock_guard lock(control->sending);
    shutdown(fd, SHUT_RDWR);
}

class PixelConnection {
    const int fd, role;
    const uint64_t id;
    const std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    std::shared_ptr<Buffer> buffers[VEXA_WIRE_MAX_BUFFERS];
    std::deque<Freed> waiting;

    bool Reply(uint32_t type, uint32_t index, uint32_t serial = 0) {
        vexa_wire m = vexa_wire_make(type, 0);
        m.buffer.index = index;
        m.serial = serial;
        return vexa_wire_send(fd, &m, nullptr, 0);
    }

    bool Receive(const vexa_wire &m) {
        AHardwareBuffer *raw = nullptr;
        if (buffers[m.buffer.index] || AHardwareBuffer_recvHandleFromUnixSocket(fd, &raw) || !raw) return false;
        const bool turned = m.buffer.flags & VEXA_TURNED;
        auto buffer = std::make_shared<Buffer>(raw, m.buffer.width, m.buffer.height, turned);
        AHardwareBuffer_Desc got;
        AHardwareBuffer_describe(raw, &got);
        // Android's compositor aborts on formats it cannot compose with the GPU, BGRA among them, and
        // the phone's whole interface goes down with it. Only the one every app uses gets there.
        if (got.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM || got.layers != 1 || !(got.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE) ||
            got.width != uint32_t(turned ? m.buffer.height : m.buffer.width) || got.height != uint32_t(turned ? m.buffer.width : m.buffer.height)) {
            Log("refused a buffer of %ux%u, format %u, usage 0x%llx", got.width, got.height, got.format, static_cast<unsigned long long>(got.usage));
            return false;
        }
        buffers[m.buffer.index] = std::move(buffer);
        return Reply(VEXA_READY, m.buffer.index);
    }

    // Tells the process about buffers whose last reader is done.
    bool PassOn() {
        for (auto item = waiting.begin(); item != waiting.end();) {
            if (item->fence >= 0 && !vexa_wire_wait(item->fence, 0)) {
                ++item;
                continue;
            }
            if (item->fence >= 0) close(item->fence);
            const Freed done = *item;
            item = waiting.erase(item);
            if (!Reply(VEXA_RELEASE, done.index, done.serial)) return false;
        }
        return true;
    }

public:
    PixelConnection(int descriptor, int kind, uint64_t owner) : fd(descriptor), role(kind), id(owner) {}
    PixelConnection(const PixelConnection &) = delete;
    ~PixelConnection() {
        for (const auto &item : waiting) if (item.fence >= 0) close(item.fence);
        desktop.Forget(role, id);
    }

    void Run() {
        while (mailbox->event >= 0) {
            std::vector<pollfd> watched{{fd, POLLIN, 0}, {mailbox->event, POLLIN, 0}};
            for (const auto &item : waiting) if (item.fence >= 0) watched.push_back({item.fence, POLLIN, 0});
            if (poll(watched.data(), watched.size(), -1) < 0) {
                if (errno == EINTR) continue;
                return;
            }
            if (watched[1].revents) {
                eventfd_t ignored;
                eventfd_read(mailbox->event, &ignored);
                std::lock_guard lock(mailbox->mutex);
                waiting.insert(waiting.end(), mailbox->freed.begin(), mailbox->freed.end());
                mailbox->freed.clear();
            }
            if (!PassOn()) return;
            if (!watched[0].revents) continue;
            vexa_wire m;
            if (!vexa_wire_receive(fd, &m)) return;
            if (m.type == VEXA_BUFFER) {
                if (!Receive(m)) return;
            } else if (m.type == VEXA_PRESENT && buffers[m.buffer.index]) {
                desktop.Present(role, id, {buffers[m.buffer.index], mailbox, m.buffer.index, m.serial, bool(m.buffer.flags & VEXA_OPAQUE)});
            } else return;
        }
    }
};

void ServeConnection(int fd) {
    pthread_setname_np(pthread_self(), "vexa-desktop");
    // Whoever stops in the middle of a record must not hold this forever; between records it may be long.
    vexa_wire_limit(fd, SO_SNDTIMEO, 300);
    vexa_wire m;
    if (vexa_wire_wait(fd, 2000) && vexa_wire_receive(fd, &m) && m.type == VEXA_HELLO) {
        if (m.hello.role == VEXA_ROLE_CONTROL) ServeControl(fd, m.hello.pid);
        else if (m.hello.role == VEXA_ROLE_WINDOW || m.hello.role == VEXA_ROLE_SURFACE) PixelConnection(fd, m.hello.role, m.id).Run();
    }
    close(fd);
}

void Listen(int socket) {
    for (;;) {
        const int client = accept4(socket, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            break; // nativeStop
        }
        ucred peer{};
        socklen_t size = sizeof peer;
        if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != getuid()) close(client);
        else std::thread(ServeConnection, client).detach();
    }
    close(socket);
}

void SendMotion(const Motion &motion) {
    vexa_wire m = vexa_wire_make(VEXA_MOTION, 0);
    m.motion.x = motion.x;
    m.motion.y = motion.y;
    m.motion.dx = motion.dx;
    m.motion.dy = motion.dy;
    m.motion.relative = motion.relative;
    if (const auto input = desktop.Input()) input->Send(m, true);
    if (!motion.relative) desktop.MoveCursor();
}

void SendInput(const vexa_wire &m) {
    ControlRef input;
    {
        std::lock_guard lock(desktop.mutex);
        input = desktop.Input();
    }
    if (input) input->Send(m);
}
} // namespace

#define VEXA_JNI(type, name) extern "C" JNIEXPORT type JNICALL Java_com_critical_vexaemulator_winedrv_WineDisplay_##name

/// Starts a session. -1 when this phone or this path cannot do it.
VEXA_JNI(jint, nativeListen)(JNIEnv *env, jobject self, jstring socketPath, jint width, jint height, jint rate) {
    if (!Supported() || !vexa_wire_sane_size(width, height) || rate <= 0) return -1;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const char *path = env->GetStringUTFChars(socketPath, nullptr);
    if (!path) return -1;
    const bool fits = std::strlen(path) < sizeof address.sun_path;
    if (fits) std::strcpy(address.sun_path, path);
    env->ReleaseStringUTFChars(socketPath, path);
    if (!fits) return -1;
    const int socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (socket < 0) return -1;
    unlink(address.sun_path);
    if (bind(socket, reinterpret_cast<sockaddr *>(&address), sizeof address) || listen(socket, 16)) {
        Log("no desktop: %s", std::strerror(errno));
        close(socket);
        return -1;
    }
    {
        std::lock_guard lock(listenerMutex);
        env->GetJavaVM(&machine);
        if (listener) env->DeleteGlobalRef(listener);
        listener = env->NewGlobalRef(self);
        onClipboard = env->GetMethodID(env->GetObjectClass(self), "onClipboard", "([B)V");
    }
    desktop.Reset({width, height, rate});
    std::thread(Listen, socket).detach();
    return socket;
}

/// Ends the accept loop, which closes the socket, and every connection.
VEXA_JNI(void, nativeStop)(JNIEnv *env, jobject self, jint socket) {
    shutdown(socket, SHUT_RDWR);
    {
        std::lock_guard lock(listenerMutex);
        if (listener && env->IsSameObject(listener, self)) {
            env->DeleteGlobalRef(listener);
            listener = nullptr;
        } else return; // a newer session has taken over
    }
    desktop.Reset({1280, 720, 60});
}

VEXA_JNI(void, nativeSetView)(JNIEnv *env, jobject, jobject surface, jint width, jint height, jfloat rate, jboolean stretch) {
    desktop.SetView(surface ? ANativeWindow_fromSurface(env, surface) : nullptr, width, height, rate, stretch);
}

/// The mouse went this far.
VEXA_JNI(void, nativeMove)(JNIEnv *, jobject, jfloat dx, jfloat dy) {
    std::lock_guard lock(desktop.mutex);
    SendMotion(desktop.Cursor().Move(dx, dy));
}

/// Mouse or finger are at this place of the view.
VEXA_JNI(void, nativePlace)(JNIEnv *, jobject, jfloat x, jfloat y, jboolean first) {
    std::lock_guard lock(desktop.mutex);
    const Placement place = desktop.Place();
    SendMotion(desktop.Cursor().Place(place.X(x), place.Y(y), first));
}

VEXA_JNI(void, nativeButton)(JNIEnv *, jobject, jint button, jboolean down) {
    vexa_wire m = vexa_wire_make(VEXA_BUTTON, 0);
    m.button.button = button;
    m.button.down = down;
    SendInput(m);
}

VEXA_JNI(void, nativeWheel)(JNIEnv *, jobject, jint delta, jboolean horizontal) {
    vexa_wire m = vexa_wire_make(VEXA_WHEEL, 0);
    m.wheel.delta = delta;
    m.wheel.horizontal = horizontal;
    SendInput(m);
}

/// False if a PC keyboard has no such key.
VEXA_JNI(jboolean, nativeKey)(JNIEnv *, jobject, jint keyCode, jboolean down) {
    vexa_wire m = vexa_wire_make(VEXA_KEY, 0);
    if (!(m.key.scan = ScanCode(keyCode))) return false;
    m.key.down = down;
    SendInput(m);
    return true;
}

VEXA_JNI(void, nativeText)(JNIEnv *, jobject, jchar unit) { SendInput(vexa_wire_make(VEXA_TEXT, unit)); }

VEXA_JNI(void, nativeClipboard)(JNIEnv *env, jobject, jbyteArray text) {
    std::string bytes(size_t(env->GetArrayLength(text)), '\0');
    if (bytes.size() > VEXA_WIRE_MAX_PAYLOAD) return;
    env->GetByteArrayRegion(text, 0, jsize(bytes.size()), reinterpret_cast<jbyte *>(bytes.data()));
    desktop.SetClipboard(std::move(bytes));
}
