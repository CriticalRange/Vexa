#pragma once
// The display's rhythm for presentation that is not paced by itself: the X server and the direct
// route (x11/direct_present.h) take a frame at any time and show the newest one.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace Vexa {
/// The player's switch in the side menu.
inline bool VsyncOff() {
    using namespace std::chrono_literals;
    static std::chrono::steady_clock::time_point read{};
    static bool off = false;
    const auto now = std::chrono::steady_clock::now();
    if (read.time_since_epoch().count() && now - read < 250ms) return off;
    read = now;
    char text[8]{};
    if (const char *path = std::getenv("VEXA_VSYNC_FILE"))
        if (FILE *file = std::fopen(path, "r")) {
            if (!std::fgets(text, sizeof text, file)) text[0] = 0;
            std::fclose(file);
        }
    return off = !std::strncmp(text, "off", 3);
}

inline double RefreshRate() {
    static const double rate = [] {
        const char *value = std::getenv("VEXA_REFRESH_RATE");
        return value ? std::atof(value) : 0.0;
    }();
    return rate;
}

/// Waits until `interval` refreshes have passed since the last call. The caller serializes: the
/// presents of a process share one display.
inline void Pace(int interval = 1) {
    const double rate = RefreshRate();
    if (rate < 20 || interval < 1 || VsyncOff()) return;
    static std::chrono::steady_clock::time_point previous{};
    const auto period = std::chrono::nanoseconds(static_cast<int64_t>(1e9 / rate * interval));
    const auto due = previous + period, now = std::chrono::steady_clock::now();
    if (now < due) std::this_thread::sleep_until(due);
    // A late frame starts a new rhythm instead of letting the next ones catch up.
    previous = now > due + period / 4 ? now : due;
}
} // namespace Vexa
