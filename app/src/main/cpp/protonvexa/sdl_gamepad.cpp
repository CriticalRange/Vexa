// libSDL2-2.0.so for Proton VEXA: the part of SDL that Wine's winebus uses for controllers.
//
// VEXA reads the phone's controllers and its on-screen pad itself and writes each change to a file
// (VEXA_PAD_FILE) as four little-endian integers: 7, control, value, 0. Controls 0-14 are
// SDL_GameControllerButton, 100-105 are 100 + SDL_GameControllerAxis. This library shows them to
// Wine as one Xbox 360 controller, from which Windows programs get XInput, DirectInput and HID.
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define EXPORT extern "C" __attribute__((visibility("default")))

// As in SDL 2's public headers; the union is 56 bytes there.
struct ButtonEvent { uint32_t type, timestamp; int32_t which; uint8_t button, state, padding[2]; };
struct AxisEvent { uint32_t type, timestamp; int32_t which; uint8_t axis, padding[3]; int16_t value; uint16_t padding4; };
struct DeviceEvent { uint32_t type, timestamp; int32_t which; };
union SDL_Event {
    uint32_t type;
    ButtonEvent button;
    AxisEvent axis;
    DeviceEvent device;
    uint8_t size[56];
};
static_assert(sizeof(SDL_Event) == 56);
struct SDL_JoystickGUID { uint8_t data[16]; };

namespace {

constexpr uint32_t kJoyDeviceAdded = 0x605, kControllerAxis = 0x650, kControllerButtonDown = 0x651, kControllerButtonUp = 0x652, kUserEvent = 0x8000;
constexpr int kButtons = 15, kAxes = 6, kPadRecord = 7, kAxisBase = 100;
constexpr const char *kName = "Xbox 360 Controller";

const auto start = std::chrono::steady_clock::now();
std::mutex mutex;
std::deque<SDL_Event> events;
std::array<std::atomic<uint8_t>, kButtons> buttons{};
std::array<std::atomic<int16_t>, kAxes> axes{};
std::atomic<uint32_t> nextUserEvent{kUserEvent};
int file = -1, watch = -1;
off_t position = 0;
int pad; // its address is the handle of both the joystick and the controller

uint32_t Ticks() {
    return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
}

void Apply(int control, int value) {
    SDL_Event event{};
    if (control >= 0 && control < kButtons) {
        const uint8_t down = value != 0;
        if (buttons[control].exchange(down) == down) return; // Wine counts d-pad changes; repeats would drift.
        event.button = {down ? kControllerButtonDown : kControllerButtonUp, Ticks(), 0, uint8_t(control), down, {}};
    } else if (control >= kAxisBase && control < kAxisBase + kAxes) {
        const auto position = int16_t(value < -32768 ? -32768 : value > 32767 ? 32767 : value);
        if (axes[control - kAxisBase].exchange(position) == position) return;
        event.axis = {kControllerAxis, Ticks(), 0, uint8_t(control - kAxisBase), {}, position, 0};
    } else {
        return;
    }
    events.push_back(event);
}

void ReadRecords() {
    if (file < 0) return;
    struct stat info{};
    if (!fstat(file, &info) && info.st_size < position) position = 0; // VEXA starts over when the file gets long
    std::array<int32_t, 4 * 64> records;
    for (;;) {
        const ssize_t count = pread(file, records.data(), sizeof records, position);
        const ssize_t whole = count > 0 ? count / 16 : 0;
        for (ssize_t i = 0; i < whole; ++i)
            if (records[i * 4] == kPadRecord) Apply(records[i * 4 + 1], records[i * 4 + 2]);
        position += whole * 16;
        if (whole < 64) return;
    }
}

} // namespace

EXPORT int SDL_Init(uint32_t) {
    std::lock_guard lock(mutex);
    const char *path = std::getenv("VEXA_PAD_FILE");
    if (!path || !*path || file >= 0) return 0;
    file = open(path, O_RDONLY | O_CREAT | O_CLOEXEC, 0600);
    if (file < 0) {
        std::fprintf(stderr, "[VEXA][PAD] cannot open %s: %s\n", path, std::strerror(errno));
        return 0;
    }
    position = lseek(file, 0, SEEK_END) & ~off_t(15);
    watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (watch >= 0) inotify_add_watch(watch, path, IN_MODIFY);
    SDL_Event event{};
    event.device = {kJoyDeviceAdded, Ticks(), 0};
    events.push_back(event);
    std::fprintf(stderr, "[VEXA][PAD] controller connected\n");
    return 0;
}

EXPORT int SDL_WaitEventTimeout(SDL_Event *out, int timeout) {
    for (int attempt = 0;; ++attempt) {
        {
            std::lock_guard lock(mutex);
            if (events.empty()) ReadRecords();
            if (!events.empty()) {
                *out = events.front();
                events.pop_front();
                return 1;
            }
        }
        if (attempt) break;
        pollfd descriptor{watch, POLLIN, 0};
        if (poll(&descriptor, watch >= 0 ? 1 : 0, timeout) > 0) {
            char discarded[1024];
            while (read(watch, discarded, sizeof discarded) > 0) {}
        }
    }
    out->type = 0;
    return 0;
}

EXPORT int SDL_PushEvent(const SDL_Event *event) {
    std::lock_guard lock(mutex);
    events.push_back(*event);
    return 1;
}
EXPORT uint32_t SDL_RegisterEvents(int count) { return nextUserEvent.fetch_add(uint32_t(count)); }
EXPORT uint32_t SDL_GetTicks() { return Ticks(); }
EXPORT const char *SDL_GetError() { return "not available"; }
EXPORT void SDL_LogSetPriority(int, int) {}
EXPORT int SDL_SetHintWithPriority(const char *, const char *, int) { return 1; }

EXPORT void *SDL_JoystickOpen(int index) { return index == 0 && file >= 0 ? &pad : nullptr; }
EXPORT void SDL_JoystickClose(void *) {}
EXPORT int SDL_JoystickEventState(int state) { return state; }
EXPORT int SDL_JoystickInstanceID(void *) { return 0; }
EXPORT const char *SDL_JoystickName(void *) { return kName; }
EXPORT uint16_t SDL_JoystickGetVendor(void *) { return 0x045e; }
EXPORT uint16_t SDL_JoystickGetProduct(void *) { return 0x028e; }
EXPORT uint16_t SDL_JoystickGetProductVersion(void *) { return 0x0114; }
EXPORT const char *SDL_JoystickGetSerial(void *) { return nullptr; }
EXPORT int SDL_JoystickGetType(void *) { return 1; /* SDL_JOYSTICK_TYPE_GAMECONTROLLER */ }
EXPORT SDL_JoystickGUID SDL_JoystickGetGUID(void *) { return {{3, 0, 0, 0, 0x5e, 4, 0, 0, 0x8e, 2, 0, 0, 0x14, 1, 0, 0}}; }
EXPORT void SDL_JoystickGetGUIDString(SDL_JoystickGUID guid, char *out, int size) {
    for (int i = 0; i < 16 && 2 * i + 2 < size; ++i) std::snprintf(out + 2 * i, 3, "%02x", guid.data[i]);
}
EXPORT int SDL_JoystickNumAxes(void *) { return kAxes; }
EXPORT int SDL_JoystickNumButtons(void *) { return kButtons; }
EXPORT int SDL_JoystickNumBalls(void *) { return 0; }
EXPORT int SDL_JoystickNumHats(void *) { return 0; }
EXPORT int16_t SDL_JoystickGetAxis(void *, int axis) { return axis >= 0 && axis < kAxes ? axes[axis].load() : int16_t(0); }
EXPORT uint8_t SDL_JoystickGetHat(void *, int) { return 0; }

EXPORT int SDL_IsGameController(int index) { return index == 0; }
EXPORT void *SDL_GameControllerOpen(int index) { return SDL_JoystickOpen(index); }
EXPORT void SDL_GameControllerClose(void *) {}
EXPORT int SDL_GameControllerEventState(int state) { return state; }
EXPORT int SDL_GameControllerAddMapping(const char *) { return 0; }
EXPORT const char *SDL_GameControllerName(void *) { return kName; }
EXPORT int16_t SDL_GameControllerGetAxis(void *handle, int axis) { return SDL_JoystickGetAxis(handle, axis); }
EXPORT uint8_t SDL_GameControllerGetButton(void *, int button) { return button >= 0 && button < kButtons ? buttons[button].load() : uint8_t(0); }

// Vibration is not offered; winebus then leaves it out of the device's description.
EXPORT int SDL_JoystickRumble(void *, uint16_t, uint16_t, uint32_t) { return -1; }
EXPORT int SDL_JoystickRumbleTriggers(void *, uint16_t, uint16_t, uint32_t) { return -1; }
EXPORT int SDL_JoystickIsHaptic(void *) { return 0; }
EXPORT void *SDL_HapticOpenFromJoystick(void *) { return nullptr; }
EXPORT void SDL_HapticClose(void *) {}
EXPORT void SDL_HapticDestroyEffect(void *, int) {}
EXPORT unsigned SDL_HapticQuery(void *) { return 0; }
EXPORT int SDL_HapticRumbleSupported(void *) { return 0; }
#define NO_HAPTICS(name) EXPORT int name() { return -1; }
NO_HAPTICS(SDL_HapticGetEffectStatus)
NO_HAPTICS(SDL_HapticNewEffect)
NO_HAPTICS(SDL_HapticNumAxes)
NO_HAPTICS(SDL_HapticPause)
NO_HAPTICS(SDL_HapticRumbleInit)
NO_HAPTICS(SDL_HapticRumblePlay)
NO_HAPTICS(SDL_HapticRumbleStop)
NO_HAPTICS(SDL_HapticRunEffect)
NO_HAPTICS(SDL_HapticSetAutocenter)
NO_HAPTICS(SDL_HapticSetGain)
NO_HAPTICS(SDL_HapticStopAll)
NO_HAPTICS(SDL_HapticStopEffect)
NO_HAPTICS(SDL_HapticUnpause)
NO_HAPTICS(SDL_HapticUpdateEffect)
