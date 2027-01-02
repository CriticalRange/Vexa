// The activity's side of direct_present.h: a layer over the X server's view that shows the game's
// own buffers. Android scales them in the display hardware when it can.
#include "direct_present.h"

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#include <cerrno>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <jni.h>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

using Vexa::X11::DirectMessage;
using Vexa::X11::DirectType;
using Vexa::X11::kDirectMaxBuffers;

namespace {
template <class... T> void Log(const char *format, T... values) { __android_log_print(ANDROID_LOG_INFO, "VexaDirect", format, values...); }

// Newer than the oldest Android VEXA runs on.
using SetBufferWithRelease = void (*)(ASurfaceTransaction *, ASurfaceControl *, AHardwareBuffer *, int, void *, void (*)(void *, int));
using SetBackPressure = void (*)(ASurfaceTransaction *, ASurfaceControl *, bool);
using SetPosition = void (*)(ASurfaceTransaction *, ASurfaceControl *, int32_t, int32_t);
using SetScale = void (*)(ASurfaceTransaction *, ASurfaceControl *, float, float);
using SetTransform = void (*)(ASurfaceTransaction *, ASurfaceControl *, int32_t);
template <class T> T Optional(const char *name) { return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name)); }

struct Freed {
    uint32_t index, serial;
    int fence;
    bool hidden; // not a buffer: the layer is gone
};
// Written by Android's callback threads, which may outlive the session.
struct Mailbox {
    std::mutex mutex;
    std::deque<Freed> freed;
    int event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    ~Mailbox() {
        for (const auto &item : freed) if (item.fence >= 0) close(item.fence);
        if (event >= 0) close(event);
    }
    void Wake() { eventfd_write(event, 1); }
    void Push(Freed item) {
        {
            std::lock_guard lock(mutex);
            freed.push_back(item);
        }
        Wake();
    }
};
struct Layer {
    ASurfaceControl *const control;
    explicit Layer(ASurfaceControl *owned) : control(owned) {}
    Layer(const Layer &) = delete;
    ~Layer() { ASurfaceControl_release(control); }
};
struct Released {
    std::shared_ptr<Mailbox> mailbox;
    std::shared_ptr<Layer> layer;
    uint32_t index, serial;
    bool any;
};

std::mutex viewMutex;
ANativeWindow *view = nullptr;
ARect target{};
float refreshRate = 0;
bool viewTurned = false; // landscape on an upright panel; otherwise turned buffers gain nothing
uint32_t viewGeneration = 0; // a new surface ends the sessions drawn on the old one
std::weak_ptr<Mailbox> active[8];

class Session {
    const int fd;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();
    AHardwareBuffer *buffers[kDirectMaxBuffers]{};
    AHardwareBuffer_Desc descriptions[kDirectMaxBuffers]{};
    std::shared_ptr<Layer> layer;
    uint32_t generation = 0;
    uint32_t shownIndex = 0, shownSerial = 0;
    bool shown = false;
    std::deque<Freed> waiting;

    bool Reply(DirectType type, uint32_t index = 0, uint32_t serial = 0) {
        DirectMessage message;
        message.type = type;
        message.index = index;
        message.serial = serial;
        return send(fd, &message, sizeof message, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof message);
    }

    bool Receive(const DirectMessage &message) {
        if (message.index >= kDirectMaxBuffers || buffers[message.index]) return false;
        AHardwareBuffer *buffer = nullptr;
        if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &buffer) || !buffer) return false;
        AHardwareBuffer_Desc &description = descriptions[message.index];
        AHardwareBuffer_describe(buffer, &description);
        // Android's compositor aborts on formats it cannot compose with the GPU, BGRA among them, and
        // the phone's whole interface goes down with it. Only the one every app uses gets there.
        constexpr uint64_t kNeeded = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
        if (description.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM || description.layers != 1 || (description.usage & kNeeded) != kNeeded) {
            Log("refused a buffer of format %u usage 0x%llx", description.format, static_cast<unsigned long long>(description.usage));
            AHardwareBuffer_release(buffer);
            return false;
        }
        buffers[message.index] = buffer;
        return Reply(DirectType::Ready, message.index);
    }

    bool Present(const DirectMessage &message) {
        if (message.index >= kDirectMaxBuffers || !buffers[message.index]) return false;
        ARect destination;
        float rate;
        {
            std::lock_guard lock(viewMutex);
            if (!view || generation != viewGeneration || target.right <= target.left || target.bottom <= target.top) return false;
            if (!layer) {
                ASurfaceControl *control = ASurfaceControl_createFromWindow(view, "VEXA game");
                if (!control) return false;
                layer = std::make_shared<Layer>(control);
                shown = false;
                Log("showing %ux%u directly at %d,%d-%d,%d", descriptions[message.index].width, descriptions[message.index].height,
                    target.left, target.top, target.right, target.bottom);
            }
            destination = target;
            rate = refreshRate;
        }
        static const auto setWithRelease = Optional<SetBufferWithRelease>("ASurfaceTransaction_setBufferWithRelease");
        static const auto setBackPressure = Optional<SetBackPressure>("ASurfaceTransaction_setEnableBackPressure");
        static const auto setPosition = Optional<SetPosition>("ASurfaceTransaction_setPosition");
        static const auto setScale = Optional<SetScale>("ASurfaceTransaction_setScale");
        static const auto setTransform = Optional<SetTransform>("ASurfaceTransaction_setBufferTransform");
        if (!setPosition || !setScale || !setTransform) return false;
        ASurfaceControl *control = layer->control;
        ASurfaceTransaction *transaction = ASurfaceTransaction_create();
        if (setWithRelease) {
            // Without the layer: it would keep itself, and so its last buffer, alive.
            setWithRelease(transaction, control, buffers[message.index], -1, new Released{mailbox, nullptr, message.index, message.serial, true},
                           [](void *context, int fence) {
                               std::unique_ptr<Released> released(static_cast<Released *>(context));
                               released->mailbox->Push({released->index, released->serial, fence, false});
                           });
        } else {
            // The buffer before this one is free once this one is on the screen.
            ASurfaceTransaction_setBuffer(transaction, control, buffers[message.index], -1);
            ASurfaceTransaction_setOnComplete(transaction, new Released{mailbox, layer, shownIndex, shownSerial, shown},
                                              [](void *context, ASurfaceTransactionStats *stats) {
                                                  std::unique_ptr<Released> released(static_cast<Released *>(context));
                                                  const int fence = ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, released->layer->control);
                                                  if (released->any) released->mailbox->Push({released->index, released->serial, fence, false});
                                                  else if (fence >= 0) close(fence);
                                              });
        }
        // The buffers are turned (quarter_turn.h), so their width is the frame's height.
        const auto &size = descriptions[message.index];
        setTransform(transaction, control, ANATIVEWINDOW_TRANSFORM_ROTATE_270);
        setPosition(transaction, control, destination.left, destination.top);
        setScale(transaction, control, float(destination.right - destination.left) / size.height, float(destination.bottom - destination.top) / size.width);
        ASurfaceTransaction_setBufferTransparency(transaction, control, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
        if (!shown) {
            ASurfaceTransaction_setZOrder(transaction, control, 1);
            ASurfaceTransaction_setVisibility(transaction, control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
            if (rate > 0) ASurfaceTransaction_setFrameRate(transaction, control, rate, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
            // One frame per refresh, in order, as the game's FIFO swapchain promises.
            if (setBackPressure) setBackPressure(transaction, control, true);
        }
        ASurfaceTransaction_apply(transaction);
        ASurfaceTransaction_delete(transaction);
        shown = true;
        shownIndex = message.index;
        shownSerial = message.serial;
        return true;
    }

    void Hide(bool tell, uint32_t serial = 0) {
        if (!layer) {
            if (tell) mailbox->Push({0, serial, -1, true});
            return;
        }
        ASurfaceTransaction *transaction = ASurfaceTransaction_create();
        ASurfaceTransaction_setVisibility(transaction, layer->control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        ASurfaceTransaction_reparent(transaction, layer->control, nullptr);
        if (tell)
            ASurfaceTransaction_setOnComplete(transaction, new Released{mailbox, layer, 0, serial, true},
                                              [](void *context, ASurfaceTransactionStats *) {
                                                  std::unique_ptr<Released> released(static_cast<Released *>(context));
                                                  released->mailbox->Push({0, released->serial, -1, true});
                                              });
        ASurfaceTransaction_apply(transaction);
        ASurfaceTransaction_delete(transaction);
        layer.reset();
        shown = false;
    }

    // Tells the game about buffers whose last reader is done.
    bool PassOn() {
        for (auto item = waiting.begin(); item != waiting.end();) {
            pollfd fence{item->fence, POLLIN, 0};
            if (item->fence >= 0 && poll(&fence, 1, 0) == 0) {
                ++item;
                continue;
            }
            if (item->fence >= 0) close(item->fence);
            const Freed done = *item;
            item = waiting.erase(item);
            if (!(done.hidden ? Reply(DirectType::Hidden, 0, done.serial) : Reply(DirectType::Release, done.index, done.serial))) return false;
        }
        return true;
    }

public:
    explicit Session(int descriptor) : fd(descriptor) {}
    ~Session() {
        Hide(false);
        for (const auto &item : waiting) if (item.fence >= 0) close(item.fence);
        for (auto *buffer : buffers) if (buffer) AHardwareBuffer_release(buffer);
        close(fd);
    }

    bool Attach() {
        std::lock_guard lock(viewMutex);
        if (!view || !viewTurned || mailbox->event < 0) {
            Log("refused a game: %s", !view ? "no view" : "the display is upright");
            return false;
        }
        generation = viewGeneration;
        for (auto &slot : active) if (slot.expired()) {
            slot = mailbox;
            return true;
        }
        return false;
    }

    void Run() {
        for (;;) {
            std::vector<pollfd> watched{{fd, POLLIN, 0}, {mailbox->event, POLLIN, 0}};
            for (const auto &item : waiting) if (item.fence >= 0) watched.push_back({item.fence, POLLIN, 0});
            if (poll(watched.data(), watched.size(), -1) < 0 && errno != EINTR) return;
            if (watched[1].revents) {
                eventfd_t ignored;
                eventfd_read(mailbox->event, &ignored);
                std::lock_guard lock(mailbox->mutex);
                waiting.insert(waiting.end(), mailbox->freed.begin(), mailbox->freed.end());
                mailbox->freed.clear();
            }
            {
                std::lock_guard lock(viewMutex);
                if (generation != viewGeneration) return;
            }
            if (!PassOn()) return;
            if (!watched[0].revents) continue;
            DirectMessage message;
            if (recv(fd, &message, sizeof message, MSG_WAITALL) != static_cast<ssize_t>(sizeof message) || message.magic != DirectMessage::kMagic) return;
            bool good = false;
            if (message.type == DirectType::Buffer) good = Receive(message);
            else if (message.type == DirectType::Present) good = Present(message);
            else if (message.type == DirectType::Hide) Hide(true, message.serial), good = true;
            if (!good) return;
        }
    }
};

void Serve(int listener) {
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
        std::thread([client] {
            pthread_setname_np(pthread_self(), "vexa-direct");
            Session session(client);
            if (session.Attach()) session.Run();
        }).detach();
    }
    close(listener);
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
    std::thread(Serve, listener).detach();
    return listener;
}

// Ends the accept loop, which closes the listener.
extern "C" JNIEXPORT void JNICALL Java_com_critical_vexaemulator_x11_DirectDisplay_nativeStop(JNIEnv *, jobject, jint listener) {
    shutdown(listener, SHUT_RDWR);
}

extern "C" JNIEXPORT void JNICALL Java_com_critical_vexaemulator_x11_DirectDisplay_nativeSetView(JNIEnv *env, jobject, jobject surface, jint left, jint top, jint right, jint bottom, jfloat rate, jboolean turned) {
    ANativeWindow *window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    std::lock_guard lock(viewMutex);
    target = {left, top, right, bottom};
    refreshRate = rate;
    viewTurned = turned;
    if (window == view) {
        if (window) ANativeWindow_release(window);
        return;
    }
    if (view) ANativeWindow_release(view);
    view = window;
    ++viewGeneration;
    for (auto &slot : active) if (auto mailbox = slot.lock()) mailbox->Wake();
}
