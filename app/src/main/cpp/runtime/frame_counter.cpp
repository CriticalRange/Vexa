#include "frame_counter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>

// What GameStats.kt reads for the statistics over the game: frames shown so far, and the longest
// time between two of them in microseconds, which the reader sets back to zero.
namespace {
std::mutex g_mutex;
std::string g_path;

struct FrameCounter {
    std::atomic<uint32_t> frames;
    std::atomic<uint32_t> longest_us;
};
static_assert(sizeof(FrameCounter) == 8 && std::atomic<uint32_t>::is_always_lock_free);

FrameCounter *OpenFrameCounter() {
    std::string path;
    if (const char *file = std::getenv("VEXA_FRAMES_FILE")) { // Proton VEXA has no guest system.
        path = file;
    } else {
        std::lock_guard<std::mutex> lock(g_mutex);
        path = g_path;
    }
    if (path.empty()) return nullptr;
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return nullptr;
    void *page = ftruncate(fd, sizeof(FrameCounter)) == 0
        ? mmap(nullptr, sizeof(FrameCounter), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    return page == MAP_FAILED ? nullptr : static_cast<FrameCounter *>(page);
}

}

void Vexa::FrameCounterIn(const std::string &path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_path = path;
}

extern "C" __attribute__((visibility("default")))
void Vexa_FrameShown() {
    static FrameCounter *const counter = OpenFrameCounter();
    if (!counter) return;
    static std::atomic<int64_t> previous{0};
    const int64_t now = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const int64_t last = previous.exchange(now, std::memory_order_relaxed);
    counter->frames.fetch_add(1, std::memory_order_relaxed);
    if (!last || now <= last) return;
    const auto gap = static_cast<uint32_t>(std::min<int64_t>(now - last, 60'000'000));
    auto longest = counter->longest_us.load(std::memory_order_relaxed);
    while (gap > longest && !counter->longest_us.compare_exchange_weak(longest, gap, std::memory_order_relaxed)) {}
}
