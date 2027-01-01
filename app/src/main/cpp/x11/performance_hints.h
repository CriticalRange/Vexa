#pragma once
#include <algorithm>
#include <android/log.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace Vexa::X11 {
// Android's performance hints: the threads that make the frames and how long a frame took, from
// which the phone raises its clocks in time. VEXA_ADPF=0 turns them off.
class PerformanceHints {
    void *session = nullptr;
    int (*report)(void *, int64_t) = nullptr;
    bool disabled = false;
    unsigned frames = 0;

    // The present thread and the ones that used the most CPU time so far.
    static std::vector<int32_t> FrameThreads() {
        std::vector<std::pair<unsigned long, int32_t>> threads;
        if (DIR *directory = opendir("/proc/self/task")) {
            while (const dirent *entry = readdir(directory)) {
                const int32_t tid = std::atoi(entry->d_name);
                char path[64], line[512]{};
                std::snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
                FILE *file = tid > 0 ? std::fopen(path, "r") : nullptr;
                if (!file) continue;
                if (!std::fgets(line, sizeof line, file)) line[0] = 0;
                std::fclose(file);
                unsigned long user = 0, system = 0;
                const char *fields = std::strrchr(line, ')');
                if (fields && std::sscanf(fields + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &user, &system) == 2)
                    threads.emplace_back(user + system, tid);
            }
            closedir(directory);
        }
        std::sort(threads.rbegin(), threads.rend());
        std::vector<int32_t> result{gettid()};
        for (const auto &[ticks, tid] : threads)
            if (tid != result.front() && ticks && result.size() < 6) result.push_back(tid);
        return result;
    }

    void Start(int64_t target) {
        // By then a game's render threads exist and have shown themselves.
        if (++frames != 300) return;
        const char *wanted = std::getenv("VEXA_ADPF");
        void *library = wanted && !std::strcmp(wanted, "0") ? nullptr : dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        disabled = true;
        if (!library) return;
        const auto manager = reinterpret_cast<void *(*)()>(dlsym(library, "APerformanceHint_getManager"));
        const auto create = reinterpret_cast<void *(*)(void *, const int32_t *, size_t, int64_t)>(dlsym(library, "APerformanceHint_createSession"));
        report = reinterpret_cast<int (*)(void *, int64_t)>(dlsym(library, "APerformanceHint_reportActualWorkDuration"));
        void *service = manager && create && report ? manager() : nullptr;
        if (!service) return;
        const auto threads = FrameThreads();
        session = create(service, threads.data(), threads.size(), target);
        disabled = !session;
        __android_log_print(ANDROID_LOG_INFO, "VEXA", "performance hints %s for %zu threads", session ? "on" : "refused", threads.size());
    }

public:
    /// How long the frame took without waiting for the display, and the display's rate.
    void Frame(std::chrono::nanoseconds work, double rate) {
        if (disabled || rate < 20) return;
        const auto target = static_cast<int64_t>(1e9 / rate);
        if (!session) return Start(target);
        // A frame faster than the display must not be taken as leave to lower the clocks.
        if (work.count() > 0 && work.count() < 1000000000) report(session, std::max<int64_t>(work.count(), target * 9 / 10));
    }
};
} // namespace Vexa::X11
