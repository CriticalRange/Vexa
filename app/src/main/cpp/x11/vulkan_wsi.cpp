#define VK_USE_PLATFORM_ANDROID_KHR
#include "vulkan_wsi.h"
#include "x11_present.h"
#include "performance_hints.h"
#include "../runtime/frame_counter.h"
#include "direct_present.h"
#include "quarter_turn.h"
#include <algorithm>
#include <atomic>
#include <android/hardware_buffer.h>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>
#include "present_result.h"
#include "ownership_command_cache.h"
#include <unistd.h>

namespace {
// stderr is a file in the guest artifact directory, so stdio block-buffers it.
// A stuck present is stopped with SIGKILL, which would drop that buffer.
void WsiLog(const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  std::vfprintf(stderr, fmt, args);
  va_end(args);
  std::fflush(stderr);
}
// Synthetic handles are private to this WSI. Never pass them to the Android
// ICD.
struct Surface {
  uint32_t window;
};
struct PresentFence {
  VkDevice device;
  VkFence fence{};
  ~PresentFence();
};
struct Image {
  VkImage image{};
  VkDeviceMemory memory{};
  // Some Android ICDs expose a BGRA AHB as RGBA to Vulkan. Keep the guest's
  // BGRA image and convert into the separately imported transport image.
  VkImage transportImage{};
  VkDeviceMemory transportMemory{};
  VkImage unormImage{}; // sRGB bit-preserving staging before channel conversion.
  VkDeviceMemory unormMemory{};
  bool unormInitialized = false;
  // Command buffers are reusable after their existing completion/IdleNotify
  // contract. First-use layouts need one different recording, never a weaker barrier.
  Vexa::X11::OwnershipCommandCache ownershipCache;
  VkExtent3D extent{};
  AHardwareBuffer *buffer{};
  // What Android shows when it can do without the X server: the frame turned to the panel's
  // direction. Then `buffer` gets no copy.
  AHardwareBuffer *shown{};
  VkImage shownImage{};
  VkDeviceMemory shownMemory{};
  VkCommandBuffer directCommand{};
  bool forDirect = false; // the submitted frame has no copy for the X server
  // The X server reads `buffer`. It keeps the last frame it was given until it gets another one,
  // so while Android shows the frames this must not hold up `image`, which it never sees.
  bool withX = false;
  uint32_t pixmap{};
  // busy: X11 or Android may still read it. direct: Android may, since the present `serial`.
  bool acquired = false, busy = false, initialized = false, direct = false;
  uint32_t serial = 0;
  // In flight between caller-side submission and X11 accepting the pixmap.
  bool pending = false;
  std::shared_ptr<PresentFence> presentFence;
  VkFence acquireFence{};
  bool acquireSubmitted = false;
  VkCommandBuffer acquireCommand{}, releaseCommand{};
  VkQueryPool releaseQueries{};
};
struct CpuProfileSample {
  uint32_t count = 0;
  double totalUs = 0, maxUs = 0;
};
struct Swapchain {
  VkDevice device;
  VkQueue queue;
  uint32_t family;
  VkCommandPool pool{};
  Vexa::X11::QuarterTurn turn;
  uint32_t window, serial = 0;
  float timestampPeriod = 0;
  uint32_t timestampBits = 0;
  CpuProfileSample acquireCpu, presentCpu, releaseToSendCpu, sendCpu;
  int64_t workerBeatMs = 0; // Worker-only, per-chain diagnostic cadence.
  uint32_t gpuProfileSamples = 0;
  double gpuProfileTotalUs = 0, gpuProfileMaxUs = 0;
  // Terminal failures stay latched until this swapchain is destroyed.
  VkResult deferredError = VK_SUCCESS;
  bool destroyed = false;
  bool direct = false; // New frames skip the copy for the X server; set by the worker.
  bool retired = false; // Replacement forbids acquires, not outstanding presents.
  std::mutex stateMutex;
  std::condition_variable changed;
  struct Job {
    std::shared_ptr<PresentFence> completion;
    uint32_t image, serial;
    // Caller fence from VkSwapchainPresentFenceInfoEXT. Not owned.
    VkFence guest{};
    std::chrono::steady_clock::time_point queued{};
  };
  std::deque<Job> jobs;
  std::thread worker;
  int wakeFd = -1;
  ~Swapchain() { if (wakeFd >= 0) close(wakeFd); }
  Vexa::X11::PresentConnection connection;
  std::vector<Image> images;
};
std::mutex mutex;
std::unordered_map<VkDevice, uint32_t> deviceFamilies;
struct TimestampSupport { float period; uint32_t bits; };
std::unordered_map<VkDevice, TimestampSupport> deviceTimestamps;
bool GpuProfileEnabled() {
  static const bool enabled = [] {
    const char* value = std::getenv("VEXA_GPU_PROFILE");
    return value && std::strcmp(value, "1") == 0;
  }();
  return enabled;
}
// Caller holds stateMutex. CPU elapsed durations include scheduling/waits;
// they must not be summed with overlapping GPU timestamps or called active work.
void CpuProfile(Swapchain &s, CpuProfileSample &sample, const char *scope,
                std::chrono::steady_clock::time_point start,
                std::chrono::steady_clock::time_point end = {}) {
  if (!GpuProfileEnabled()) return;
  if (end == std::chrono::steady_clock::time_point{}) end = std::chrono::steady_clock::now();
  const double us = std::chrono::duration<double, std::micro>(end - start).count();
  sample.totalUs += us;
  sample.maxUs = std::max(sample.maxUs, us);
  if (++sample.count == 120) {
    WsiLog("[VEXA][CPU-PROFILE] scope=x11-%s window=%u samples=%u meanUs=%.3f maxUs=%.3f source=monotonic-wall\n",
        scope, s.window, sample.count, sample.totalUs / sample.count, sample.maxUs);
    sample = {};
  }
}
uint64_t TimestampDelta(uint64_t start, uint64_t end, uint32_t bits) {
  if (!bits || bits > 64) return 0;
  const uint64_t mask = bits == 64 ? UINT64_MAX : (uint64_t(1) << bits) - 1;
  return (end - start) & mask;
}
std::unordered_map<VkSurfaceKHR, std::unique_ptr<Surface>> surfaces;
std::unordered_map<VkSwapchainKHR, std::shared_ptr<Swapchain>> chains;
// Guest queue entry points and WSI's internal ownership submits share these
// gates. Acquire is allowed to run concurrently with guest queue operations.
struct QueueState {
  VkDevice device{};
  std::mutex mutex;
};
std::mutex queuesMutex;
std::unordered_map<VkQueue, std::shared_ptr<QueueState>> queues;
// Present-hang trace. Off unless VEXA_X11_SYNC_TRACE is 1, flush, or ring.
// 1 and flush write every event. ring stores a fixed in-memory log and dumps
// it once when the oldest present job stays VK_NOT_READY for 3s.
// recorded-submit means a matching vkQueueSubmit was logged. It does not mean
// the GPU retired that signal. gpu=unqueried marks that per-event record.
// A timeline counter in the dump is a separate vkGetSemaphoreCounterValue.
enum class SyncMode { Off, Flush, Ring };
struct SemState {
  uint64_t epoch = 0;
  uint64_t generation = 0;
  uint64_t signalSeq = 0;
  VkQueue signalQueue = VK_NULL_HANDLE;
  bool outstanding = false;
  bool timeline = false;
  bool alive = false;
};
// Taken at the submit. Later submits overwrite SemState, so the dump must not
// re-read the map for these fields.
struct SyncSemSnap {
  uint64_t handle = 0;
  uint64_t epoch = 0;
  uint64_t generation = 0;
  uint64_t value = 0;
  uint64_t signalSeq = 0;
  uint64_t signalQueue = 0;
  uint8_t recorded = 0;
  uint8_t timeline = 0;
};
constexpr uint32_t kSyncWaitCap = 4;
constexpr uint32_t kSyncSignalCap = 4;
constexpr uint32_t kSyncCbCap = 2;
constexpr uint32_t kSyncImageCap = 4;
constexpr uint32_t kSyncRingCap = 8192;
struct SyncEvent {
  uint64_t seq = 0;
  const char *kind = nullptr;
  int tid = 0;
  uint32_t serial = 0;
  uint64_t queue = 0;
  uint64_t fence = 0;
  uint64_t fenceGen = 0;
  uint32_t cbCount = 0;
  uint8_t cbClipped = 0;
  uint64_t cb[kSyncCbCap]{};
  uint64_t cbGen[kSyncCbCap]{};
  uint32_t waitCount = 0;
  uint8_t waitClipped = 0;
  SyncSemSnap waits[kSyncWaitCap]{};
  uint32_t signalCount = 0;
  uint8_t signalClipped = 0;
  SyncSemSnap signals[kSyncSignalCap]{};
  uint32_t imageCount = 0;
  uint8_t imagesClipped = 0;
  uint32_t images[kSyncImageCap]{};
};
static_assert(std::is_trivially_copyable_v<SyncEvent>);
std::mutex syncMutex;
std::unordered_map<uint64_t, SemState> syncSemaphores;
std::unordered_map<uint64_t, uint64_t> syncFences;
std::unordered_map<uint64_t, uint64_t> syncCommands;
std::atomic<uint64_t> syncSeq{0};
std::atomic<uint32_t> syncLines{0};
std::once_flag syncOnce;
SyncMode syncMode = SyncMode::Off;
bool syncFlushHeader = false;
bool syncDumped = false;
uint32_t syncRingPos = 0;
uint32_t syncRingCount = 0;
uint64_t syncRingTotal = 0;
SyncEvent syncRing[kSyncRingCap];
SyncEvent syncDumpStorage[kSyncRingCap];
thread_local const char *syncKind = "guest";
thread_local uint64_t lastSyncSeq = 0;
thread_local uint32_t syncImageCount = 0;
thread_local uint32_t syncImages[8]{};
constexpr uint32_t kSyncLineCap = 20000;
bool SyncTraceOn() {
  std::call_once(syncOnce, [] {
    const char *env = std::getenv("VEXA_X11_SYNC_TRACE");
    if (env && (std::strcmp(env, "1") == 0 || std::strcmp(env, "flush") == 0))
      syncMode = SyncMode::Flush;
    else if (env && std::strcmp(env, "ring") == 0)
      syncMode = SyncMode::Ring;
  });
  return syncMode != SyncMode::Off;
}
bool SyncRingOn() {
  return SyncTraceOn() && syncMode == SyncMode::Ring;
}
int SyncTid() {
  thread_local int tid = static_cast<int>(gettid());
  return tid;
}
void SyncRingPush(const SyncEvent &event) {
  syncRing[syncRingPos] = event;
  syncRingPos = (syncRingPos + 1) % kSyncRingCap;
  if (syncRingCount < kSyncRingCap)
    ++syncRingCount;
  ++syncRingTotal;
}
uint64_t HandleKey(const void *handle) {
  return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle));
}
void SyncEmit(const std::string &line) {
  const uint32_t n = syncLines.fetch_add(1);
  if (n < kSyncLineCap)
    WsiLog("%s\n", line.c_str());
  else if (n == kSyncLineCap)
    WsiLog("[VEXA][X11-WSI] sync truncated at %u\n", kSyncLineCap);
}
struct SyncKind {
  const char *prev;
  explicit SyncKind(const char *kind) : prev(syncKind) { syncKind = kind; }
  ~SyncKind() { syncKind = prev; }
};
struct SyncImages {
  uint32_t prev;
  explicit SyncImages(uint32_t image) : prev(syncImageCount) {
    syncImages[0] = image;
    syncImageCount = 1;
  }
  SyncImages(const uint32_t *images, uint32_t count) : prev(syncImageCount) {
    syncImageCount = std::min(count, 8u);
    for (uint32_t n = 0; n < syncImageCount; ++n)
      syncImages[n] = images[n];
  }
  ~SyncImages() { syncImageCount = prev; }
};
void TimelineValues(const void *next, const uint64_t *&waitValues, uint32_t &waitCount,
                    const uint64_t *&signalValues, uint32_t &signalCount) {
  waitValues = nullptr;
  signalValues = nullptr;
  waitCount = 0;
  signalCount = 0;
  for (auto s = reinterpret_cast<const VkBaseInStructure *>(next); s; s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)
      continue;
    auto info = reinterpret_cast<const VkTimelineSemaphoreSubmitInfo *>(s);
    waitValues = info->pWaitSemaphoreValues;
    waitCount = info->waitSemaphoreValueCount;
    signalValues = info->pSignalSemaphoreValues;
    signalCount = info->signalSemaphoreValueCount;
  }
}
void NoteFlushHeader() {
  if (syncFlushHeader)
    return;
  syncFlushHeader = true;
  WsiLog("[VEXA][X11-WSI] sync source=recorded-vkQueueSubmit gpu-completion=not-implied\n");
}
// Caller holds syncMutex. Lifetime events are not GPU completions.
void RecordLifetimeLocked(const char *kind, uint64_t handle, uint64_t epoch, bool timeline) {
  if (syncMode == SyncMode::Ring) {
    SyncEvent event{};
    event.seq = ++syncSeq;
    event.kind = kind;
    event.tid = SyncTid();
    event.signalCount = 1;
    event.signals[0].handle = handle;
    event.signals[0].epoch = epoch;
    event.signals[0].timeline = timeline ? 1 : 0;
    SyncRingPush(event);
    return;
  }
  NoteFlushHeader();
  char buf[192];
  std::snprintf(buf, sizeof(buf), "[VEXA][X11-WSI] sync kind=%s handle=0x%llx epoch=%llu timeline=%d",
                kind, static_cast<unsigned long long>(handle), static_cast<unsigned long long>(epoch),
                timeline ? 1 : 0);
  SyncEmit(buf);
}
void LogSyncBatch(VkQueue queue, VkFence fence, const VkSemaphore *waits, const uint64_t *waitValues,
                  uint32_t waitCount, const VkCommandBuffer *commands, uint32_t commandCount,
                  const VkSemaphore *signals, const uint64_t *signalValues, uint32_t signalCount) {
  if (!SyncTraceOn())
    return;
  std::lock_guard lock(syncMutex);
  const bool ring = syncMode == SyncMode::Ring;
  const uint64_t seq = ++syncSeq;
  lastSyncSeq = seq;
  SyncEvent event{};
  std::string line;
  char buf[320];
  if (ring) {
    event.seq = seq;
    event.kind = syncKind ? syncKind : "guest";
    event.tid = SyncTid();
    event.queue = HandleKey(queue);
    event.imageCount = syncImageCount;
    event.imagesClipped = syncImageCount > kSyncImageCap ? 1 : 0;
    const uint32_t imageStore = std::min(syncImageCount, kSyncImageCap);
    for (uint32_t n = 0; n < imageStore; ++n)
      event.images[n] = syncImages[n];
  } else {
    NoteFlushHeader();
    line = "[VEXA][X11-WSI] sync seq=" + std::to_string(seq) + " kind=";
    line += syncKind ? syncKind : "guest";
    std::snprintf(buf, sizeof(buf), " queue=0x%llx", static_cast<unsigned long long>(HandleKey(queue)));
    line += buf;
  }
  if (!fence) {
    if (!ring)
      line += " fence=-";
  } else {
    const uint64_t key = HandleKey(fence);
    const uint64_t gen = ++syncFences[key];
    if (ring) {
      event.fence = key;
      event.fenceGen = gen;
    } else {
      std::snprintf(buf, sizeof(buf), " fence=0x%llx:g%llu", static_cast<unsigned long long>(key),
                    static_cast<unsigned long long>(gen));
      line += buf;
    }
  }
  if (!ring)
    line += " cb=";
  if (!commandCount || !commands) {
    if (!ring)
      line += "-";
  } else {
    if (ring) {
      event.cbCount = commandCount;
      event.cbClipped = commandCount > kSyncCbCap ? 1 : 0;
    }
    for (uint32_t n = 0; n < commandCount; ++n) {
      const uint64_t key = HandleKey(commands[n]);
      const uint64_t gen = ++syncCommands[key];
      if (ring) {
        if (n < kSyncCbCap) {
          event.cb[n] = key;
          event.cbGen[n] = gen;
        }
      } else {
        std::snprintf(buf, sizeof(buf), "%s0x%llx:g%llu", n ? "," : "", static_cast<unsigned long long>(key),
                      static_cast<unsigned long long>(gen));
        line += buf;
      }
    }
  }
  if (!ring)
    line += " wait=";
  if (!waitCount || !waits) {
    if (!ring)
      line += "-";
  } else {
    if (ring) {
      event.waitCount = waitCount;
      event.waitClipped = waitCount > kSyncWaitCap ? 1 : 0;
    }
    for (uint32_t n = 0; n < waitCount; ++n) {
      const uint64_t key = HandleKey(waits[n]);
      const uint64_t value = waitValues ? waitValues[n] : 0;
      auto &sem = syncSemaphores[key];
      const bool timelineWait = sem.timeline || value != 0;
      const bool recorded = timelineWait ? sem.signalSeq != 0 && sem.generation >= value : sem.outstanding;
      if (ring) {
        if (n < kSyncWaitCap) {
          auto &snap = event.waits[n];
          snap.handle = key;
          snap.epoch = sem.epoch;
          snap.generation = sem.generation;
          snap.value = value;
          snap.signalSeq = sem.signalSeq;
          snap.signalQueue = HandleKey(sem.signalQueue);
          snap.recorded = recorded ? 1 : 0;
          snap.timeline = timelineWait ? 1 : 0;
        }
      } else {
        std::snprintf(buf, sizeof(buf),
                      "%s0x%llx:e%llu:g%llu:v%llu:sig%llu@q0x%llx:%s gpu=unqueried", n ? "," : "",
                      static_cast<unsigned long long>(key), static_cast<unsigned long long>(sem.epoch),
                      static_cast<unsigned long long>(sem.generation), static_cast<unsigned long long>(value),
                      static_cast<unsigned long long>(sem.signalSeq),
                      static_cast<unsigned long long>(HandleKey(sem.signalQueue)),
                      recorded ? "recorded-submit" : "no-recorded-submit");
        line += buf;
      }
      if (!sem.timeline && !value)
        sem.outstanding = false;
    }
  }
  if (!ring)
    line += " signal=";
  if (!signalCount || !signals) {
    if (!ring)
      line += "-";
  } else {
    if (ring) {
      event.signalCount = signalCount;
      event.signalClipped = signalCount > kSyncSignalCap ? 1 : 0;
    }
    for (uint32_t n = 0; n < signalCount; ++n) {
      const uint64_t key = HandleKey(signals[n]);
      const uint64_t value = signalValues ? signalValues[n] : 0;
      auto &sem = syncSemaphores[key];
      if (value) {
        sem.timeline = true;
        sem.generation = value;
        sem.outstanding = false;
      } else {
        sem.generation += 1;
        sem.outstanding = true;
      }
      sem.signalSeq = seq;
      sem.signalQueue = queue;
      if (ring) {
        if (n < kSyncSignalCap) {
          auto &snap = event.signals[n];
          snap.handle = key;
          snap.epoch = sem.epoch;
          snap.generation = sem.generation;
          snap.value = value;
          snap.signalSeq = seq;
          snap.signalQueue = HandleKey(queue);
          snap.recorded = 1;
          snap.timeline = sem.timeline ? 1 : 0;
        }
      } else {
        std::snprintf(buf, sizeof(buf), "%s0x%llx:e%llu:g%llu:v%llu source=recorded-submit gpu=unqueried",
                      n ? "," : "", static_cast<unsigned long long>(key),
                      static_cast<unsigned long long>(sem.epoch), static_cast<unsigned long long>(sem.generation),
                      static_cast<unsigned long long>(value));
        line += buf;
      }
    }
  }
  if (!ring && syncImageCount) {
    line += " images=";
    for (uint32_t n = 0; n < syncImageCount; ++n) {
      std::snprintf(buf, sizeof(buf), "%s%u", n ? "," : "", syncImages[n]);
      line += buf;
    }
  }
  if (ring)
    SyncRingPush(event);
  else
    SyncEmit(line);
}
void LogSubmitInfo(VkQueue queue, VkFence fence, const VkSubmitInfo *info) {
  const uint64_t *waitValues = nullptr;
  const uint64_t *signalValues = nullptr;
  uint32_t waitValueCount = 0;
  uint32_t signalValueCount = 0;
  if (info)
    TimelineValues(info->pNext, waitValues, waitValueCount, signalValues, signalValueCount);
  const uint32_t waits = info ? info->waitSemaphoreCount : 0;
  const uint32_t signals = info ? info->signalSemaphoreCount : 0;
  LogSyncBatch(queue, fence, info ? info->pWaitSemaphores : nullptr,
               waitValues && waitValueCount == waits ? waitValues : nullptr, waits,
               info ? info->pCommandBuffers : nullptr, info ? info->commandBufferCount : 0,
               info ? info->pSignalSemaphores : nullptr,
               signalValues && signalValueCount == signals ? signalValues : nullptr, signals);
}
bool SemaphoreIsTimeline(const VkSemaphoreCreateInfo *info) {
  if (!info)
    return false;
  for (auto s = reinterpret_cast<const VkBaseInStructure *>(info->pNext); s; s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO)
      continue;
    return reinterpret_cast<const VkSemaphoreTypeCreateInfo *>(s)->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE;
  }
  return false;
}
void *library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
template <typename T> T Load(const char *name) {
  return reinterpret_cast<T>(dlsym(library, name));
}
#define FN(n) Load<PFN_##n>(#n)
VkResult CreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo *info,
                         const VkAllocationCallbacks *alloc, VkSemaphore *out) {
  const VkResult result = FN(vkCreateSemaphore)(device, info, alloc, out);
  if (result != VK_SUCCESS || !out || !*out || !SyncTraceOn())
    return result;
  std::lock_guard lock(syncMutex);
  auto &sem = syncSemaphores[HandleKey(*out)];
  sem.epoch += 1;
  sem.generation = 0;
  sem.signalSeq = 0;
  sem.signalQueue = VK_NULL_HANDLE;
  sem.outstanding = false;
  sem.timeline = SemaphoreIsTimeline(info);
  sem.alive = true;
  RecordLifetimeLocked("sem-create", HandleKey(*out), sem.epoch, sem.timeline);
  return result;
}
void DestroySemaphore(VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks *alloc) {
  if (semaphore && SyncTraceOn()) {
    std::lock_guard lock(syncMutex);
    auto &sem = syncSemaphores[HandleKey(semaphore)];
    RecordLifetimeLocked("sem-destroy", HandleKey(semaphore), sem.epoch, sem.timeline);
    sem.outstanding = false;
    sem.signalSeq = 0;
    sem.alive = false;
  }
  FN(vkDestroySemaphore)(device, semaphore, alloc);
}
PresentFence::~PresentFence() {
  if (fence) FN(vkDestroyFence)(device, fence, nullptr);
}
std::shared_ptr<QueueState> Queue(VkQueue queue) {
  std::lock_guard lock(queuesMutex);
  auto &state = queues[queue];
  if (!state) state = std::make_shared<QueueState>();
  return state;
}
VkResult Submit(VkQueue queue, uint32_t count, const VkSubmitInfo *info, VkFence fence) {
  auto state = Queue(queue);
  std::lock_guard lock(state->mutex);
  const VkResult result = FN(vkQueueSubmit)(queue, count, info, fence);
  if (result == VK_SUCCESS && SyncTraceOn()) {
    if (!count || !info)
      LogSyncBatch(queue, fence, nullptr, nullptr, 0, nullptr, 0, nullptr, nullptr, 0);
    else
      for (uint32_t n = 0; n < count; ++n)
        LogSubmitInfo(queue, n + 1 == count ? fence : VK_NULL_HANDLE, info + n);
  }
  return result;
}
void LogSubmit2(VkQueue queue, VkFence fence, const VkSubmitInfo2 *info) {
  if (!info) {
    LogSyncBatch(queue, fence, nullptr, nullptr, 0, nullptr, 0, nullptr, nullptr, 0);
    return;
  }
  std::vector<VkSemaphore> waits(info->waitSemaphoreInfoCount);
  std::vector<uint64_t> waitValues(info->waitSemaphoreInfoCount);
  std::vector<VkCommandBuffer> commands(info->commandBufferInfoCount);
  std::vector<VkSemaphore> signals(info->signalSemaphoreInfoCount);
  std::vector<uint64_t> signalValues(info->signalSemaphoreInfoCount);
  for (uint32_t n = 0; n < info->waitSemaphoreInfoCount && info->pWaitSemaphoreInfos; ++n) {
    waits[n] = info->pWaitSemaphoreInfos[n].semaphore;
    waitValues[n] = info->pWaitSemaphoreInfos[n].value;
  }
  for (uint32_t n = 0; n < info->commandBufferInfoCount && info->pCommandBufferInfos; ++n)
    commands[n] = info->pCommandBufferInfos[n].commandBuffer;
  for (uint32_t n = 0; n < info->signalSemaphoreInfoCount && info->pSignalSemaphoreInfos; ++n) {
    signals[n] = info->pSignalSemaphoreInfos[n].semaphore;
    signalValues[n] = info->pSignalSemaphoreInfos[n].value;
  }
  LogSyncBatch(queue, fence, waits.empty() ? nullptr : waits.data(),
               waitValues.empty() ? nullptr : waitValues.data(), info->waitSemaphoreInfoCount,
               commands.empty() ? nullptr : commands.data(), info->commandBufferInfoCount,
               signals.empty() ? nullptr : signals.data(),
               signalValues.empty() ? nullptr : signalValues.data(), info->signalSemaphoreInfoCount);
}
VkResult Submit2Impl(VkQueue queue, uint32_t count, const VkSubmitInfo2 *info, VkFence fence, bool khr) {
  auto state = Queue(queue);
  std::lock_guard lock(state->mutex);
  auto fn = khr ? reinterpret_cast<PFN_vkQueueSubmit2>(FN(vkQueueSubmit2KHR)) : FN(vkQueueSubmit2);
  if (!fn)
    return VK_ERROR_EXTENSION_NOT_PRESENT;
  const VkResult result = fn(queue, count, info, fence);
  if (result == VK_SUCCESS && SyncTraceOn()) {
    if (!count || !info)
      LogSyncBatch(queue, fence, nullptr, nullptr, 0, nullptr, 0, nullptr, nullptr, 0);
    else
      for (uint32_t n = 0; n < count; ++n)
        LogSubmit2(queue, n + 1 == count ? fence : VK_NULL_HANDLE, info + n);
  }
  return result;
}
VkResult Submit2(VkQueue q, uint32_t n, const VkSubmitInfo2 *info, VkFence f) {
  return Submit2Impl(q, n, info, f, false);
}
VkResult Submit2KHR(VkQueue q, uint32_t n, const VkSubmitInfo2 *info, VkFence f) {
  return Submit2Impl(q, n, info, f, true);
}
VkResult BindSparse(VkQueue queue, uint32_t count, const VkBindSparseInfo *info, VkFence fence) {
  auto state = Queue(queue);
  std::lock_guard lock(state->mutex);
  const VkResult result = FN(vkQueueBindSparse)(queue, count, info, fence);
  if (result == VK_SUCCESS && SyncTraceOn()) {
    SyncKind kind("sparse");
    if (!count || !info) {
      LogSyncBatch(queue, fence, nullptr, nullptr, 0, nullptr, 0, nullptr, nullptr, 0);
    } else {
      for (uint32_t n = 0; n < count; ++n) {
        const uint64_t *waitValues = nullptr;
        const uint64_t *signalValues = nullptr;
        uint32_t waitValueCount = 0;
        uint32_t signalValueCount = 0;
        TimelineValues(info[n].pNext, waitValues, waitValueCount, signalValues, signalValueCount);
        const uint32_t waits = info[n].waitSemaphoreCount;
        const uint32_t signals = info[n].signalSemaphoreCount;
        LogSyncBatch(queue, n + 1 == count ? fence : VK_NULL_HANDLE, info[n].pWaitSemaphores,
                     waitValues && waitValueCount == waits ? waitValues : nullptr, waits, nullptr, 0,
                     info[n].pSignalSemaphores,
                     signalValues && signalValueCount == signals ? signalValues : nullptr, signals);
      }
    }
  }
  return result;
}
VkResult QueueIdle(VkQueue queue) {
  auto state = Queue(queue);
  std::lock_guard lock(state->mutex);
  return FN(vkQueueWaitIdle)(queue);
}
VkResult DeviceIdle(VkDevice device) {
  std::vector<std::shared_ptr<QueueState>> states;
  {
    std::lock_guard lock(queuesMutex);
    for (auto &[queue, state] : queues)
      if (state->device == device) states.push_back(state);
  }
  // Every DeviceIdle uses the same order. A queue wait only locks its own
  // queue, so an unrelated queue can still submit a semaphore signal.
  std::sort(states.begin(), states.end());
  std::vector<std::unique_lock<std::mutex>> locks;
  for (auto &state : states) locks.emplace_back(state->mutex);
  return FN(vkDeviceWaitIdle)(device);
}
template <class H, class P> H Handle(P *p) { return (H)(uintptr_t)p; }
VkResult Fail(const char *why, VkResult code = VK_ERROR_FEATURE_NOT_PRESENT) {
  WsiLog( "[VEXA][X11-WSI] %s\n", why);
  return code;
}
VkResult Reject(const char *field) {
  char why[96];
  std::snprintf(why, sizeof(why), "%s unsupported", field);
  return Fail(why);
}
VkResult RejectValue(const char *field, long long value) {
  char why[96];
  std::snprintf(why, sizeof(why), "%s %lld unsupported", field, value);
  return Fail(why);
}
VkResult RejectSType(VkStructureType type) {
  char why[64];
  std::snprintf(why, sizeof(why), "sType %d unsupported", static_cast<int>(type));
  return Fail(why);
}
// DXVK waits on a present fence unless the result is device-lost or OOM.
// OUT_OF_DATE and SURFACE_LOST still signal.
bool PresentSignalsFence(VkResult result) {
  return result != VK_ERROR_DEVICE_LOST &&
         result != VK_ERROR_OUT_OF_DEVICE_MEMORY &&
         result != VK_ERROR_OUT_OF_HOST_MEMORY;
}
void SignalPresentFence(VkQueue queue, VkFence fence) {
  if (!fence) return;
  SyncKind kind("present-fence");
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  const VkResult result = Submit(queue, 1, &submit, fence);
  if (result != VK_SUCCESS)
    WsiLog( "[VEXA][X11-WSI] present fence signal failed: %d\n",
            static_cast<int>(result));
}
void Wake(Swapchain &s) {
  uint64_t one = 1;
  (void)write(s.wakeFd, &one, sizeof(one));
}
void LatchError(Swapchain &s, VkResult error) {
  if (s.deferredError == VK_SUCCESS || error == VK_ERROR_DEVICE_LOST)
    s.deferredError = error;
  s.changed.notify_all();
}
std::string FormatSyncEvent(const SyncEvent &event) {
  char buf[320];
  std::string line = "[VEXA][X11-WSI] sync";
  std::snprintf(buf, sizeof(buf), " seq=%llu kind=%s tid=%d", static_cast<unsigned long long>(event.seq),
                event.kind ? event.kind : "?", event.tid);
  line += buf;
  const bool lifetime = event.kind && (std::strcmp(event.kind, "sem-create") == 0 ||
                                       std::strcmp(event.kind, "sem-destroy") == 0);
  if (lifetime) {
    const auto &snap = event.signals[0];
    std::snprintf(buf, sizeof(buf),
                  " handle=0x%llx epoch=%llu timeline=%u source=recorded-%s gpu-completion=not-implied",
                  static_cast<unsigned long long>(snap.handle), static_cast<unsigned long long>(snap.epoch),
                  snap.timeline,
                  std::strcmp(event.kind, "sem-create") == 0 ? "vkCreateSemaphore" : "vkDestroySemaphore");
    line += buf;
    return line;
  }
  if (event.kind && std::strcmp(event.kind, "enqueued") == 0) {
    std::snprintf(buf, sizeof(buf),
                  " image=%u serial=%u source=recorded-present-enqueue gpu-completion=not-implied",
                  event.imageCount ? event.images[0] : 0, event.serial);
    line += buf;
    return line;
  }
  std::snprintf(buf, sizeof(buf), " queue=0x%llx", static_cast<unsigned long long>(event.queue));
  line += buf;
  if (!event.fence)
    line += " fence=-";
  else {
    std::snprintf(buf, sizeof(buf), " fence=0x%llx:g%llu", static_cast<unsigned long long>(event.fence),
                  static_cast<unsigned long long>(event.fenceGen));
    line += buf;
  }
  line += " cb=";
  if (!event.cbCount) {
    line += "-";
  } else {
    const uint32_t shown = std::min(event.cbCount, kSyncCbCap);
    for (uint32_t n = 0; n < shown; ++n) {
      std::snprintf(buf, sizeof(buf), "%s0x%llx:g%llu", n ? "," : "", static_cast<unsigned long long>(event.cb[n]),
                    static_cast<unsigned long long>(event.cbGen[n]));
      line += buf;
    }
    if (event.cbClipped) {
      std::snprintf(buf, sizeof(buf), " clipped total=%u", event.cbCount);
      line += buf;
    }
  }
  line += " wait=";
  if (!event.waitCount) {
    line += "-";
  } else {
    const uint32_t shown = std::min(event.waitCount, kSyncWaitCap);
    for (uint32_t n = 0; n < shown; ++n) {
      const auto &snap = event.waits[n];
      std::snprintf(buf, sizeof(buf), "%s0x%llx:e%llu:g%llu:v%llu:sig%llu@q0x%llx:%s gpu=unqueried", n ? "," : "",
                    static_cast<unsigned long long>(snap.handle), static_cast<unsigned long long>(snap.epoch),
                    static_cast<unsigned long long>(snap.generation), static_cast<unsigned long long>(snap.value),
                    static_cast<unsigned long long>(snap.signalSeq), static_cast<unsigned long long>(snap.signalQueue),
                    snap.recorded ? "recorded-submit" : "no-recorded-submit");
      line += buf;
    }
    if (event.waitClipped) {
      std::snprintf(buf, sizeof(buf), " clipped total=%u", event.waitCount);
      line += buf;
    }
  }
  line += " signal=";
  if (!event.signalCount) {
    line += "-";
  } else {
    const uint32_t shown = std::min(event.signalCount, kSyncSignalCap);
    for (uint32_t n = 0; n < shown; ++n) {
      const auto &snap = event.signals[n];
      std::snprintf(buf, sizeof(buf), "%s0x%llx:e%llu:g%llu:v%llu source=recorded-submit gpu=unqueried",
                    n ? "," : "", static_cast<unsigned long long>(snap.handle),
                    static_cast<unsigned long long>(snap.epoch), static_cast<unsigned long long>(snap.generation),
                    static_cast<unsigned long long>(snap.value));
      line += buf;
    }
    if (event.signalClipped) {
      std::snprintf(buf, sizeof(buf), " clipped total=%u", event.signalCount);
      line += buf;
    }
  }
  if (event.imageCount) {
    line += " images=";
    const uint32_t shown = std::min(event.imageCount, kSyncImageCap);
    for (uint32_t n = 0; n < shown; ++n) {
      std::snprintf(buf, sizeof(buf), "%s%u", n ? "," : "", event.images[n]);
      line += buf;
    }
    if (event.imagesClipped) {
      std::snprintf(buf, sizeof(buf), " clipped total=%u", event.imageCount);
      line += buf;
    }
  }
  line += " source=recorded-vkQueueSubmit gpu-completion=not-implied";
  return line;
}
struct SyncDumpWriter {
  uint32_t lines = 0;
  void Write(const std::string &line) {
    std::fputs(line.c_str(), stderr);
    std::fputc('\n', stderr);
    if ((++lines % 64) == 0)
      std::fflush(stderr);
  }
  ~SyncDumpWriter() { std::fflush(stderr); }
};
void DumpSyncRing(VkDevice device, long long ageMs, uint32_t frontImage, uint32_t frontSerial) {
  if (!SyncRingOn())
    return;
  constexpr uint32_t kTimelineCap = 64;
  struct TimelineSnap {
    uint64_t handle;
    uint64_t epoch;
    uint64_t generation;
    uint64_t signalSeq;
  };
  TimelineSnap timelines[kTimelineCap];
  uint32_t timelineCount = 0;
  int timelineClipped = 0;
  uint32_t kept = 0;
  uint64_t total = 0;
  int wrapped = 0;
  {
    std::lock_guard lock(syncMutex);
    if (syncDumped)
      return;
    syncDumped = true;
    kept = syncRingCount;
    total = syncRingTotal;
    wrapped = syncRingTotal > kSyncRingCap ? 1 : 0;
    if (kept) {
      const uint32_t start = syncRingCount < kSyncRingCap ? 0 : syncRingPos;
      const uint32_t first = std::min(kept, kSyncRingCap - start);
      std::memcpy(syncDumpStorage, syncRing + start, first * sizeof(SyncEvent));
      if (first < kept)
        std::memcpy(syncDumpStorage + first, syncRing, (kept - first) * sizeof(SyncEvent));
    }
    for (const auto &item : syncSemaphores) {
      const SemState &sem = item.second;
      if (!sem.alive || !sem.timeline)
        continue;
      if (timelineCount >= kTimelineCap) {
        timelineClipped = 1;
        break;
      }
      auto &snap = timelines[timelineCount++];
      snap.handle = item.first;
      snap.epoch = sem.epoch;
      snap.generation = sem.generation;
      snap.signalSeq = sem.signalSeq;
    }
  }
  SyncDumpWriter out;
  char buf[640];
  std::snprintf(buf, sizeof(buf),
                "[VEXA][X11-WSI] sync ring dump source=recorded-vkQueueSubmit gpu-completion=not-implied kept=%u recorded-total=%llu wrapped=%d cap=%u front-image=%u front-serial=%u ageMs=%lld completion=1 completion-source=vkGetFenceStatus trigger=vk-not-ready-3000ms",
                kept, static_cast<unsigned long long>(total), wrapped, kSyncRingCap, frontImage, frontSerial, ageMs);
  out.Write(buf);
  out.Write("[VEXA][X11-WSI] sync ring note=recorded-submit-is-a-logged-vkQueueSubmit-not-a-gpu-retirement");
  for (uint32_t n = 0; n < kept; ++n)
    out.Write(FormatSyncEvent(syncDumpStorage[n]));
  std::fflush(stderr);
  std::snprintf(buf, sizeof(buf),
                "[VEXA][X11-WSI] sync timeline-counters source=vkGetSemaphoreCounterValue count=%u clipped=%d",
                timelineCount, timelineClipped);
  out.Write(buf);
  auto getCounter = Load<PFN_vkGetSemaphoreCounterValue>("vkGetSemaphoreCounterValue");
  if (!getCounter || !device) {
    out.Write("[VEXA][X11-WSI] sync timeline-counters unavailable");
    return;
  }
  // The ring is already flushed. try_lock avoids waiting on a submit that is
  // blocked inside the ICD; skipping the query is safer than a data race.
  std::vector<std::shared_ptr<QueueState>> states;
  {
    std::lock_guard lock(queuesMutex);
    states.reserve(queues.size());
    for (auto &item : queues)
      if (item.second)
        states.push_back(item.second);
  }
  std::sort(states.begin(), states.end());
  std::vector<std::unique_lock<std::mutex>> locks;
  bool busy = false;
  for (auto &state : states) {
    std::unique_lock<std::mutex> guard(state->mutex, std::try_to_lock);
    if (!guard.owns_lock()) {
      busy = true;
      break;
    }
    locks.push_back(std::move(guard));
  }
  if (busy || states.empty()) {
    locks.clear();
    std::snprintf(buf, sizeof(buf),
                  "[VEXA][X11-WSI] sync timeline-counters skipped queue-lock-busy=%d queues=%zu",
                  busy ? 1 : 0, states.size());
    out.Write(buf);
    return;
  }
  for (uint32_t n = 0; n < timelineCount; ++n) {
    const auto &snap = timelines[n];
    auto semaphore = reinterpret_cast<VkSemaphore>(static_cast<uintptr_t>(snap.handle));
    uint64_t counter = 0;
    const VkResult result = getCounter(device, semaphore, &counter);
    if (snap.signalSeq == 0) {
      std::snprintf(buf, sizeof(buf),
                    "[VEXA][X11-WSI] sync timeline handle=0x%llx epoch=%llu last-recorded-signal=none counter=%llu counter-result=%d source=vkGetSemaphoreCounterValue",
                    static_cast<unsigned long long>(snap.handle), static_cast<unsigned long long>(snap.epoch),
                    static_cast<unsigned long long>(result == VK_SUCCESS ? counter : 0), static_cast<int>(result));
    } else if (result != VK_SUCCESS) {
      std::snprintf(buf, sizeof(buf),
                    "[VEXA][X11-WSI] sync timeline handle=0x%llx epoch=%llu last-recorded-signal-value=%llu signal-seq=%llu counter-result=%d source=vkGetSemaphoreCounterValue",
                    static_cast<unsigned long long>(snap.handle), static_cast<unsigned long long>(snap.epoch),
                    static_cast<unsigned long long>(snap.generation), static_cast<unsigned long long>(snap.signalSeq),
                    static_cast<int>(result));
    } else {
      std::snprintf(buf, sizeof(buf),
                    "[VEXA][X11-WSI] sync timeline handle=0x%llx epoch=%llu last-recorded-signal-value=%llu signal-seq=%llu counter=%llu gpu-reached-last-recorded=%s source=vkGetSemaphoreCounterValue",
                    static_cast<unsigned long long>(snap.handle), static_cast<unsigned long long>(snap.epoch),
                    static_cast<unsigned long long>(snap.generation), static_cast<unsigned long long>(snap.signalSeq),
                    static_cast<unsigned long long>(counter), counter >= snap.generation ? "yes" : "no");
    }
    out.Write(buf);
  }
}
// Read only after the existing completion fence signals, before this image
// becomes reusable. No query WAIT bit, extra queue submit or device idle.
void ReadReleaseProfile(Swapchain& s, Image& image) {
  if (!image.releaseQueries) return;
  struct Query { uint64_t value, available; } values[2]{};
  const auto result = FN(vkGetQueryPoolResults)(s.device, image.releaseQueries,
      0, 2, sizeof(values), values, sizeof(Query),
      VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
  if (result != VK_SUCCESS || !values[0].available || !values[1].available) return;
  const double us = TimestampDelta(values[0].value, values[1].value, s.timestampBits)
      * double(s.timestampPeriod) / 1000.0;
  s.gpuProfileTotalUs += us;
  s.gpuProfileMaxUs = std::max(s.gpuProfileMaxUs, us);
  if (++s.gpuProfileSamples == 120) {
    WsiLog("[VEXA][GPU-PROFILE] scope=wsi-release samples=%u meanUs=%.3f maxUs=%.3f transport=%s extent=%ux%u source=gpu-timestamp\n",
        s.gpuProfileSamples, s.gpuProfileTotalUs / s.gpuProfileSamples,
        s.gpuProfileMaxUs, image.transportImage ? "bgra-rgba-blit" : "ownership",
        image.extent.width, image.extent.height);
    s.gpuProfileSamples = 0;
    s.gpuProfileTotalUs = s.gpuProfileMaxUs = 0;
  }
}
// Decides, for the worker alone, whether frames go to Android directly (direct_present.h) or
// through the X server, which draws everything else on the screen.
VkResult Ownership(Swapchain &s, Image &i, bool acquire);
class DirectRoute {
  using Clock = std::chrono::steady_clock;
  static constexpr auto kCheckEvery = std::chrono::milliseconds(500);
  static constexpr auto kRetryEvery = std::chrono::seconds(2);
  // The X server needs a moment to draw the frame that replaces the layer.
  static constexpr auto kHideAfter = std::chrono::milliseconds(50);
  Swapchain &s;
  const std::string path = Vexa::X11::DirectPresenter::SocketPath();
  Vexa::X11::DirectPresenter presenter;
  // Questions have a connection of their own: an answer must not wait for, or break, the frames'.
  Vexa::X11::PresentConnection probe;
  bool probing = false, direct = false, hiding = false;
  const bool able = !s.images.empty() && std::all_of(s.images.begin(), s.images.end(), [](const Image &i) { return i.shown; });
  VkFence copied{};
  Clock::time_point nextCheck{}, hideAt{};
  uint32_t last = 0;
  const char *told = "";

  void Tell(const char *reason) {
    if (reason == told) return;
    told = reason;
    if (reason) WsiLog("[VEXA][X11-WSI] frames go through the X server: %s\n", reason);
    else WsiLog("[VEXA][X11-WSI] frames go straight to the display\n");
  }
  void Choose(bool straight) {
    direct = straight;
    std::lock_guard lock(s.stateMutex);
    s.direct = straight;
  }
  void FreeAll() {
    std::lock_guard lock(s.stateMutex);
    for (auto &i : s.images) i.direct = false;
  }
  const char *Obstacle() {
    if (presenter.Fd() < 0) {
      std::vector<AHardwareBuffer *> buffers;
      for (auto &i : s.images) buffers.push_back(i.shown);
      if (!presenter.Open(path, buffers, s.images[0].extent.width, s.images[0].extent.height)) {
        nextCheck = Clock::now() + kRetryEvery;
        return "the game view is not ready";
      }
      epoll_event wanted{EPOLLIN, {}};
      epoll_ctl(wake, EPOLL_CTL_ADD, presenter.Fd(), &wanted);
    }
    std::string error;
    const char *reason = nullptr;
    if (!probing && !(probing = probe.Connect("", error))) return "the X server does not answer";
    if (!probe.FillsScreen(s.window, s.images[0].extent.width, s.images[0].extent.height, reason, error)) {
      WsiLog("[VEXA][X11-WSI] screen check failed: %s\n", error.c_str());
      probing = false;
      nextCheck = Clock::now() + kRetryEvery;
      return "the X server does not answer";
    }
    return reason;
  }
  // The frame on the screen moves to the X server, so that it stays when the layer goes.
  void Leave() {
    if (!direct) return;
    Choose(false);
    auto &image = s.images[last];
    std::string error;
    bool held;
    {
      std::lock_guard lock(s.stateMutex);
      held = image.direct; // otherwise the game may be drawing into it again
    }
    if (held && s.connection.IsIdle(image.pixmap) && CopyForX(last) && s.connection.QueuePresent(s.window, image.pixmap, image.serial, error)) {
      std::lock_guard lock(s.stateMutex);
      image.busy = image.withX = true;
    }
    hiding = presenter.Fd() >= 0;
    hideAt = Clock::now() + kHideAfter;
  }
  void Lost() {
    presenter.Close();
    nextCheck = Clock::now() + kRetryEvery;
    Leave();
    hiding = false;
    FreeAll();
    Tell("the game view went away");
  }

public:
  int wake = epoll_create1(EPOLL_CLOEXEC); // the swapchain's wake-ups and the presenter's messages
  explicit DirectRoute(Swapchain &chain) : s(chain) {
    epoll_event wanted{EPOLLIN, {}};
    if (wake >= 0) epoll_ctl(wake, EPOLL_CTL_ADD, s.wakeFd, &wanted);
  }
  ~DirectRoute() {
    if (copied) FN(vkDestroyFence)(s.device, copied, nullptr);
    if (wake >= 0) close(wake);
  }
  // Makes the copy a frame for Android went without.
  bool CopyForX(uint32_t index) {
    auto &image = s.images[index];
    const VkFenceCreateInfo fresh{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    if (!copied && FN(vkCreateFence)(s.device, &fresh, nullptr, &copied) != VK_SUCCESS) return false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &image.releaseCommand;
    {
      std::lock_guard lock(s.stateMutex);
      if (Ownership(s, image, false) != VK_SUCCESS || FN(vkResetFences)(s.device, 1, &copied) != VK_SUCCESS) return false;
    }
    if (Submit(s.queue, 1, &submit, copied) != VK_SUCCESS) return false;
    return FN(vkWaitForFences)(s.device, 1, &copied, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
  }
  int WakeFd() const { return wake >= 0 ? wake : s.wakeFd; }

  // True when Android took the frame.
  bool Present(uint32_t index, uint32_t serial) {
    if (!able || path.empty() || wake < 0) return false;
    Check();
    if (!direct || !s.images[index].forDirect) return false;
    {
      // Set first: the answer may come before this thread goes on.
      std::lock_guard lock(s.stateMutex);
      s.images[index].direct = true;
      s.images[index].serial = serial;
    }
    if (presenter.Present(index, serial)) {
      last = index;
      return true;
    }
    Lost();
    return false;
  }
  void Check() {
    const auto now = Clock::now();
    if (now < nextCheck) return;
    nextCheck = now + kCheckEvery;
    const char *reason = Obstacle();
    Tell(reason);
    if (reason) Leave();
    else {
      hiding = false;
      Choose(true);
    }
  }
  // Takes in what the view answered, and looks around while no frames come.
  void Service() {
    if (presenter.Fd() >= 0) {
      std::vector<std::pair<uint32_t, uint32_t>> released;
      std::optional<uint32_t> hidden;
      const bool alive = presenter.Poll(released, hidden);
      if (!released.empty() || hidden) {
        std::lock_guard lock(s.stateMutex);
        // A layer shown since then has later serials.
        if (hidden)
          for (auto &i : s.images)
            if (int32_t(i.serial - *hidden) <= 0) i.direct = false;
        for (const auto &[index, serial] : released)
          if (index < s.images.size() && s.images[index].serial == serial) s.images[index].direct = false;
      }
      if (!alive) Lost();
    }
    if (direct) Check();
    if (hiding && Clock::now() >= hideAt) {
      hiding = false;
      if (!presenter.Hide(s.images[last].serial)) Lost();
    }
  }
  // How long the worker may sleep.
  uint64_t Timeout() const {
    if (!direct && !hiding) return UINT64_MAX;
    const auto left = (hiding ? hideAt : nextCheck) - Clock::now();
    return left.count() > 0 ? std::chrono::duration_cast<std::chrono::nanoseconds>(left).count() : 0;
  }
};
void PresentWorker(Swapchain &s) {
  bool connectionFailed = false;
  DirectRoute route(s);
  for (;;) {
    uint64_t value;
    while (read(s.wakeFd, &value, sizeof(value)) == sizeof(value)) {}
    Swapchain::Job job;
    bool haveJob;
    {
      std::lock_guard lock(s.stateMutex);
      haveJob = !s.jobs.empty();
      if (s.destroyed && !haveJob) break;
      if (haveJob) job = s.jobs.front();
    }
    if (haveJob) {
      // Short bounded waits let this chain drain X events while GPU work is
      // pending. Independent swapchains have independent workers.
      VkResult r = FN(vkWaitForFences)(s.device, 1, &job.completion->fence,
                                     VK_TRUE, 1000000);
      if (r != VK_TIMEOUT) {
        std::string error;
        if (r == VK_SUCCESS) ReadReleaseProfile(s, s.images[job.image]);
        const auto sendStart = GpuProfileEnabled() ? std::chrono::steady_clock::now()
                                                   : std::chrono::steady_clock::time_point{};
        // Only this thread changes withX. A frame made for Android whose copy the X server still
        // shows has nowhere to go when the layer just went away: it is left out.
        const bool viaX = r == VK_SUCCESS && !connectionFailed &&
            !route.Present(job.image, job.serial) &&
            !(s.images[job.image].forDirect && (s.images[job.image].withX || !route.CopyForX(job.image)));
        if (viaX && !s.connection.QueuePresent(s.window, s.images[job.image].pixmap,
                                       job.serial, error)) {
          WsiLog( "[VEXA][X11-WSI] present failed: %s\n",
                  error.c_str());
          connectionFailed = true;
        }
        const auto sendEnd = GpuProfileEnabled() ? std::chrono::steady_clock::now()
                                                 : std::chrono::steady_clock::time_point{};
        if (r == VK_SUCCESS && connectionFailed) r = VK_ERROR_SURFACE_LOST_KHR;
        const VkFence guest = job.guest;
        {
          std::lock_guard lock(s.stateMutex);
          auto &i = s.images[job.image];
          if (r == VK_SUCCESS && GpuProfileEnabled()) {
            CpuProfile(s, s.releaseToSendCpu, "release-enqueue-to-request", job.queued, sendEnd);
            CpuProfile(s, s.sendCpu, "request-send", sendStart, sendEnd);
          }
          i.pending = false;
          i.busy = r == VK_SUCCESS;
          if (viaX) i.withX = true;
          if (r == VK_SUCCESS) Vexa_FrameShown();
          if (r != VK_SUCCESS) LatchError(s, r);
          s.jobs.pop_front();
          s.changed.notify_all();
        }
        if (guest && PresentSignalsFence(r)) SignalPresentFence(s.queue, guest);
      }
    }
    std::string error;
    if (!connectionFailed && !s.connection.PollEvents(haveJob ? 0 : route.Timeout(),
                                                     route.WakeFd(), error)) {
      WsiLog( "[VEXA][X11-WSI] event stream failed: %s\n", error.c_str());
      connectionFailed = true;
      std::lock_guard lock(s.stateMutex);
      LatchError(s, VK_ERROR_SURFACE_LOST_KHR);
    }
    if (connectionFailed) s.connection.Disconnect();
    // After the wait, not before: images it finds free are handed out below, before the next one.
    route.Service();
    // Debug heartbeat used to scan/lock/query fences even with tracing off.
    if (SyncTraceOn() || GpuProfileEnabled()) {
      bool dumpRing = false;
      long long dumpAge = 0;
      uint32_t dumpImage = 0;
      uint32_t dumpSerial = 0;
      {
        std::lock_guard lock(s.stateMutex);
        bool any = false;
        for (auto &i : s.images) any |= i.busy || i.pending;
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (any && nowMs - s.workerBeatMs >= 1000) {
          s.workerBeatMs = nowMs;
          std::string state;
          for (auto &i : s.images) {
            state += i.pending ? 'P' : '-';
            state += i.busy ? 'B' : '-';
            state += i.acquired ? 'A' : '-';
            state += s.connection.IsIdle(i.pixmap) ? 'i' : 'x';
            state += i.direct ? 'D' : '-';
            state += i.withX ? 'X' : '-';
            state += ' ';
          }
          char frontText[16] = "none";
          char ageText[24] = "unqueried";
          char completionText[16] = "unqueried";
          char acquireText[16] = "unqueried";
          char serialText[16] = "none";
          if (!s.jobs.empty() && s.jobs.front().completion) {
            const auto &front = s.jobs.front();
            std::snprintf(frontText, sizeof(frontText), "%u", front.image);
            std::snprintf(serialText, sizeof(serialText), "%u", front.serial);
            const auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - front.queued)
                                   .count();
            std::snprintf(ageText, sizeof(ageText), "%lld", static_cast<long long>(ageMs));
            // vkGetFenceStatus: 0 signaled, 1 VK_NOT_READY. VK_TIMEOUT (2) belongs
            // to vkWaitForFences. -4 is VK_ERROR_DEVICE_LOST. Unqueried stays text
            // because -1 is VK_ERROR_OUT_OF_HOST_MEMORY.
            if (auto getStatus = FN(vkGetFenceStatus)) {
              if (front.completion->fence)
                std::snprintf(completionText, sizeof(completionText), "%d",
                              static_cast<int>(getStatus(s.device, front.completion->fence)));
              if (front.image < s.images.size() && s.images[front.image].acquireFence)
                std::snprintf(acquireText, sizeof(acquireText), "%d",
                              static_cast<int>(getStatus(s.device, s.images[front.image].acquireFence)));
            }
            // Ring mode only. Copy happens after this lock so the dump does not
            // hold the swapchain mutex across the write.
            if (std::strcmp(completionText, "1") == 0 && ageMs >= 3000 && SyncRingOn()) {
              dumpRing = true;
              dumpAge = ageMs;
              dumpImage = front.image;
              dumpSerial = front.serial;
            }
          }
          WsiLog(
                  "[VEXA][X11-WSI] worker jobs=%zu haveJob=%d images=%s front=%s serial=%s ageMs=%s completion=%s acquire=%s\n",
                  s.jobs.size(), int(haveJob), state.c_str(), frontText, serialText, ageText,
                  completionText, acquireText);
        }
      }
      if (dumpRing)
        DumpSyncRing(s.device, dumpAge, dumpImage, dumpSerial);
    }
    {
      std::unique_lock lock(s.stateMutex);
      for (auto &i : s.images) {
        if (connectionFailed) break;
        if (i.withX && s.connection.IsIdle(i.pixmap)) i.withX = false;
        if (i.busy && !i.direct && (!i.withX || (i.shown && s.direct))) {
          i.busy = false;
          s.changed.notify_all();
        }
      }
      if (connectionFailed && s.jobs.empty())
        s.changed.wait(lock, [&] { return s.destroyed || !s.jobs.empty(); });
    }
  }
}
template <class T>
VkResult Enumerate(const std::vector<T> &v, uint32_t *count, T *out) {
  if (!count)
    return VK_ERROR_INITIALIZATION_FAILED;
  if (!out) {
    *count = v.size();
    return VK_SUCCESS;
  }
  uint32_t n = std::min(*count, uint32_t(v.size()));
  std::copy_n(v.begin(), n, out);
  *count = n;
  return n < v.size() ? VK_INCOMPLETE : VK_SUCCESS;
}
VkResult CreateSurface(VkInstance, uint32_t window, VkSurfaceKHR *out) {
  if (!window || !out)
    return VK_ERROR_INITIALIZATION_FAILED;
  std::lock_guard lock(mutex);
  auto p = std::make_unique<Surface>();
  p->window = window;
  *out = Handle<VkSurfaceKHR>(p.get());
  surfaces.emplace(*out, std::move(p));
  return VK_SUCCESS;
}
void DestroySurface(VkInstance, VkSurfaceKHR s, const VkAllocationCallbacks *) {
  std::lock_guard lock(mutex);
  surfaces.erase(s);
}
VkResult Support(VkPhysicalDevice p, uint32_t family, VkSurfaceKHR s,
                 VkBool32 *out) {
  std::lock_guard lock(mutex);
  if (!surfaces.count(s) || !out)
    return VK_ERROR_SURFACE_LOST_KHR;
  uint32_t n = 0;
  FN(vkGetPhysicalDeviceQueueFamilyProperties)(p, &n, nullptr);
  std::vector<VkQueueFamilyProperties> q(n);
  FN(vkGetPhysicalDeviceQueueFamilyProperties)(p, &n, q.data());
  *out = family < n && (q[family].queueFlags & VK_QUEUE_GRAPHICS_BIT);
  return VK_SUCCESS;
}
VkResult Caps(VkPhysicalDevice physical, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR *out) {
  uint32_t window;
  {
    std::lock_guard lock(mutex);
    if (!out || !surfaces.count(s)) return VK_ERROR_SURFACE_LOST_KHR;
    window = surfaces.at(s)->window;
  }
  // Xlib surfaces have a concrete extent. Wine's fullscreen scaler needs the
  // real window size to distinguish the guest render mode from scanout size.
  Vexa::X11::PresentConnection connection;
  std::string error;
  uint32_t width = 0, height = 0;
  if (!connection.Connect("", error) || !connection.GetWindowSize(window, width, height, error))
    return Fail(error.c_str(), VK_ERROR_SURFACE_LOST_KHR);
  *out = {};
  out->minImageCount = 2;
  out->maxImageCount = 4;
  out->currentExtent = {width, height};
  out->minImageExtent = {1, 1};
  out->maxImageExtent = {8192, 8192};
  out->maxImageArrayLayers = 1;
  out->supportedTransforms = out->currentTransform =
      VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  out->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  out->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  // Wine's fullscreen scaler writes its replacement swapchain with compute.
  // Advertise storage only when the native unorm presentation formats support it.
  VkFormatProperties bgra{}, rgba{};
  FN(vkGetPhysicalDeviceFormatProperties)(physical, VK_FORMAT_B8G8R8A8_UNORM, &bgra);
  FN(vkGetPhysicalDeviceFormatProperties)(physical, VK_FORMAT_R8G8B8A8_UNORM, &rgba);
  if ((bgra.optimalTilingFeatures & rgba.optimalTilingFeatures) & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
    out->supportedUsageFlags |= VK_IMAGE_USAGE_STORAGE_BIT;
  return VK_SUCCESS;
}
VkResult Formats(VkPhysicalDevice physical, VkSurfaceKHR surface, uint32_t *n,
                 VkSurfaceFormatKHR *out) {
  VkPhysicalDeviceProperties properties{};
  FN(vkGetPhysicalDeviceProperties)(physical, &properties);
  std::lock_guard lock(mutex);
  if (!surfaces.count(surface))
    return VK_ERROR_SURFACE_LOST_KHR;
  std::vector<VkSurfaceFormatKHR> formats{
      {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
      {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
  // Arm's driver has the shared buffers as RGBA. A swapchain in that format is drawn into them
  // directly, a BGRA one is converted every frame. First in the list: our DXVK takes the hint.
  if (properties.vendorID == 0x13B5)
    formats.insert(formats.begin(), {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR});
  return Enumerate(formats, n, out);
}
VkResult Modes(VkPhysicalDevice, VkSurfaceKHR surface, uint32_t *n,
               VkPresentModeKHR *out) {
  std::lock_guard lock(mutex);
  if (!surfaces.count(surface))
    return VK_ERROR_SURFACE_LOST_KHR;
  return Enumerate<VkPresentModeKHR>({VK_PRESENT_MODE_FIFO_KHR}, n, out);
}
VkResult Ownership(Swapchain &s, Image &i, bool acquire) {
  if (i.ownershipCache.Reusable(acquire, i.initialized, i.unormInitialized))
    return VK_SUCCESS;
  auto cmd = acquire ? i.acquireCommand : i.releaseCommand;
  // Failed reset/recording must never leave a cache hit on the next attempt.
  i.ownershipCache.Invalidate(acquire);
  auto result = FN(vkResetCommandBuffer)(cmd, 0);
  if (result != VK_SUCCESS)
    return result;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  // The same immutable commands may be resubmitted after completion. They are
  // not simultaneous-use: acquired/pending/busy and queue fences protect reuse.
  begin.flags = 0;
  result = FN(vkBeginCommandBuffer)(cmd, &begin);
  if (result != VK_SUCCESS)
    return result;
  if (!acquire && i.releaseQueries) {
    FN(vkCmdResetQueryPool)(cmd, i.releaseQueries, 0, 2);
    FN(vkCmdWriteTimestamp)(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, i.releaseQueries, 0);
  }
  auto finishProfile = [&] {
    if (!acquire && i.releaseQueries)
      FN(vkCmdWriteTimestamp)(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, i.releaseQueries, 1);
  };
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.image = i.transportImage ? i.transportImage : i.image;
  barrier.oldLayout = acquire && !i.initialized ? VK_IMAGE_LAYOUT_UNDEFINED
                                                : VK_IMAGE_LAYOUT_GENERAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  barrier.srcQueueFamilyIndex =
      acquire ? VK_QUEUE_FAMILY_FOREIGN_EXT : s.family;
  barrier.dstQueueFamilyIndex =
      acquire ? s.family : VK_QUEUE_FAMILY_FOREIGN_EXT;
  barrier.srcAccessMask = acquire ? 0 : VK_ACCESS_MEMORY_WRITE_BIT;
  barrier.dstAccessMask =
      acquire ? (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT) : 0;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (!acquire && i.transportImage) {
    VkImageMemoryBarrier copy[3] = {barrier, barrier, barrier};
    copy[0].image = i.image;
    copy[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    copy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    copy[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    copy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    copy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    copy[1].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    copy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    const uint32_t barrierCount = i.unormImage ? 3 : 2;
    if (i.unormImage) {
      copy[2].image = i.unormImage;
      copy[2].oldLayout = i.unormInitialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
      copy[2].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      copy[2].srcAccessMask = i.unormInitialized ? VK_ACCESS_MEMORY_READ_BIT : 0;
      copy[2].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    for (auto &b : copy)
      b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    FN(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, barrierCount, copy);
    if (i.unormImage) {
      // Blitting directly from sRGB to UNORM would decode its transfer curve.
      // First preserve the encoded bits in a size-compatible UNORM image.
      VkImageCopy raw{};
      raw.srcSubresource = raw.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      raw.extent = i.extent;
      FN(vkCmdCopyImage)(cmd, i.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         i.unormImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &raw);
      auto ready = copy[2];
      ready.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      ready.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      ready.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      FN(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                               0, nullptr, 1, &ready);
    }
    VkImageBlit region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.srcOffsets[1] = region.dstOffsets[1] = {
        static_cast<int32_t>(i.extent.width), static_cast<int32_t>(i.extent.height), 1};
    // The ICD reports RGBA even for this BGRA AHB. A nearest blit converts the
    // channels rather than reinterpreting their bytes (which swaps red/blue).
    FN(vkCmdBlitImage)(cmd, i.unormImage ? i.unormImage : i.image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, i.transportImage,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
    copy[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    copy[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    copy[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    copy[0].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    copy[1] = barrier;
    copy[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    copy[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    if (i.unormImage) {
      copy[2].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      copy[2].newLayout = VK_IMAGE_LAYOUT_GENERAL;
      copy[2].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      copy[2].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    }
    FN(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                             0, nullptr, barrierCount, copy);
    finishProfile();
    result = FN(vkEndCommandBuffer)(cmd);
    if (result == VK_SUCCESS) {
      i.ownershipCache.Recorded(false, i.initialized, i.unormInitialized);
    }
    return result;
  }
  FN(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                           VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &barrier);
  finishProfile();
  result = FN(vkEndCommandBuffer)(cmd);
  if (result == VK_SUCCESS) {
    i.ownershipCache.Recorded(acquire, i.initialized, i.unormInitialized);
  }
  return result;
}
VkResult CheckSwapchainNext(const void *next) {
  for (auto s = reinterpret_cast<const VkBaseInStructure *>(next); s;
       s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
      auto list = reinterpret_cast<const VkImageFormatListCreateInfo *>(s);
      if (list->viewFormatCount && !list->pViewFormats) return Reject("format");
      for (uint32_t i = 0; i < list->viewFormatCount; ++i) {
        const VkFormat format = list->pViewFormats[i];
        if (format != VK_FORMAT_B8G8R8A8_UNORM &&
            format != VK_FORMAT_B8G8R8A8_SRGB &&
            format != VK_FORMAT_R8G8B8A8_UNORM &&
            format != VK_FORMAT_R8G8B8A8_SRGB)
          return RejectValue("format", format);
      }
    } else if (s->sType ==
               VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT) {
      auto modes =
          reinterpret_cast<const VkSwapchainPresentModesCreateInfoEXT *>(s);
      if (modes->presentModeCount && !modes->pPresentModes)
        return Reject("presentMode");
      for (uint32_t i = 0; i < modes->presentModeCount; ++i)
        if (modes->pPresentModes[i] != VK_PRESENT_MODE_FIFO_KHR)
          return RejectValue("presentMode", modes->pPresentModes[i]);
    } else {
      return RejectSType(s->sType);
    }
  }
  return VK_SUCCESS;
}
VkResult CheckSwapchainCreate(const VkSwapchainCreateInfoKHR *info) {
  const auto allowed = static_cast<VkSwapchainCreateFlagsKHR>(
      VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR);
  if (info->flags & ~allowed) return RejectValue("flags", info->flags);
  if (info->imageArrayLayers != 1)
    return RejectValue("imageArrayLayers", info->imageArrayLayers);
  if (!info->imageUsage ||
      (info->imageUsage &
       ~(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_STORAGE_BIT)))
    return RejectValue("imageUsage", info->imageUsage);
  if (info->imageSharingMode != VK_SHARING_MODE_EXCLUSIVE)
    return RejectValue("imageSharingMode", info->imageSharingMode);
  if (info->presentMode != VK_PRESENT_MODE_FIFO_KHR)
    return RejectValue("presentMode", info->presentMode);
  if (info->preTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
    return RejectValue("preTransform", info->preTransform);
  if (info->compositeAlpha != VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
    return RejectValue("compositeAlpha", info->compositeAlpha);
  if (info->imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
    return RejectValue("imageColorSpace", info->imageColorSpace);
  if (info->imageFormat != VK_FORMAT_B8G8R8A8_UNORM &&
      info->imageFormat != VK_FORMAT_B8G8R8A8_SRGB &&
      info->imageFormat != VK_FORMAT_R8G8B8A8_UNORM)
    return RejectValue("format", info->imageFormat);
  if (info->minImageCount < 2 || info->minImageCount > 4)
    return RejectValue("minImageCount", info->minImageCount);
  if (!info->imageExtent.width || !info->imageExtent.height ||
      info->imageExtent.width > 8192 || info->imageExtent.height > 8192)
    return Reject("imageExtent");
  return CheckSwapchainNext(info->pNext);
}
void Cleanup(Swapchain &s) {
  // The worker has drained all release submissions. Only an acquired image
  // that was never presented can still have WSI-owned GPU work outstanding.
  for (auto &i : s.images)
    if (i.acquireSubmitted)
      FN(vkWaitForFences)(s.device, 1, &i.acquireFence, VK_TRUE, UINT64_MAX);
  std::string error;
  if (s.pool)
    FN(vkDestroyCommandPool)(s.device, s.pool, nullptr);
  s.turn.Destroy();
  for (auto &i : s.images) {
    i.presentFence.reset();
    if (i.acquireFence)
      FN(vkDestroyFence)(s.device, i.acquireFence, nullptr);
    if (i.releaseQueries)
      FN(vkDestroyQueryPool)(s.device, i.releaseQueries, nullptr);
    if (i.busy && !i.direct)
      s.connection.WaitIdle(i.pixmap, UINT64_MAX, error);
    if (i.pixmap)
      s.connection.FreePixmap(i.pixmap, error);
    if (i.image)
      FN(vkDestroyImage)(s.device, i.image, nullptr);
    if (i.memory)
      FN(vkFreeMemory)(s.device, i.memory, nullptr);
    if (i.transportImage)
      FN(vkDestroyImage)(s.device, i.transportImage, nullptr);
    if (i.transportMemory)
      FN(vkFreeMemory)(s.device, i.transportMemory, nullptr);
    if (i.shownImage)
      FN(vkDestroyImage)(s.device, i.shownImage, nullptr);
    if (i.shownMemory)
      FN(vkFreeMemory)(s.device, i.shownMemory, nullptr);
    if (i.unormImage)
      FN(vkDestroyImage)(s.device, i.unormImage, nullptr);
    if (i.unormMemory)
      FN(vkFreeMemory)(s.device, i.unormMemory, nullptr);
    if (i.buffer)
      AHardwareBuffer_release(i.buffer);
    if (i.shown)
      AHardwareBuffer_release(i.shown);
  }
  s.connection.Disconnect();
}
VkResult CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                         const VkAllocationCallbacks *, VkSwapchainKHR *out) {
  uint32_t window, family;
  {
    std::lock_guard lock(mutex);
    if (!info || !out || !surfaces.count(info->surface))
      return VK_ERROR_SURFACE_LOST_KHR;
    if (!deviceFamilies.count(device)) return Fail("No graphics queue registered");
    window = surfaces.at(info->surface)->window;
    family = deviceFamilies.at(device);
    // Retirement takes effect even when replacement allocation fails. Keep
    // acquired images and queued presents alive until normal destruction.
    if (info->oldSwapchain) {
      auto old = chains.find(info->oldSwapchain);
      if (old == chains.end() || old->second->device != device ||
          old->second->window != window)
        return VK_ERROR_OUT_OF_DATE_KHR;
      std::lock_guard stateLock(old->second->stateMutex);
      if (old->second->retired) return VK_ERROR_OUT_OF_DATE_KHR;
      old->second->retired = true;
      old->second->changed.notify_all();
    }
  }
  if (const VkResult bad = CheckSwapchainCreate(info)) {
    WsiLog("[VEXA][X11-WSI] rejected swapchain extent=%ux%u format=%u flags=0x%x usage=0x%x\n",
           info->imageExtent.width, info->imageExtent.height, info->imageFormat, info->flags, info->imageUsage);
    return bad;
  }
  auto s = std::make_shared<Swapchain>();
  s->device = device;
  s->window = window;
  s->family = family;
  if (GpuProfileEnabled()) {
    std::lock_guard lock(mutex);
    if (auto support = deviceTimestamps.find(device); support != deviceTimestamps.end()) {
      s->timestampPeriod = support->second.period;
      s->timestampBits = support->second.bits;
    }
  }
  FN(vkGetDeviceQueue)(device, s->family, 0, &s->queue);
  VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  poolInfo.queueFamilyIndex = s->family;

  std::string error;
  if (!s->connection.Connect("", error))
    return Fail(error.c_str(), VK_ERROR_SURFACE_LOST_KHR);
  auto gdpa = FN(vkGetDeviceProcAddr);
  auto ahb = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
      gdpa(device, "vkGetAndroidHardwareBufferPropertiesANDROID"));
  if (!ahb)
    return Fail("AHB device extension not enabled",
                VK_ERROR_EXTENSION_NOT_PRESENT);
  VkResult result =
      FN(vkCreateCommandPool)(device, &poolInfo, nullptr, &s->pool);
  if (result != VK_SUCCESS)
    return result;
  VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  // Android holds a frame for about 30 ms, from before it is on the screen until the next one is.
  constexpr uint32_t kDirectImages = 6;
  const std::string displaySocket = Vexa::X11::DirectPresenter::SocketPath();
  const bool wantsShow = info->imageFormat == VK_FORMAT_R8G8B8A8_UNORM && !displaySocket.empty() &&
      !access(displaySocket.c_str(), F_OK) && !(info->imageUsage & VK_IMAGE_USAGE_STORAGE_BIT);
  const bool mayShow = wantsShow && s->turn.Create(device, [](const char *name) { return Load<PFN_vkVoidFunction>(name); },
                                                   info->imageExtent.width, info->imageExtent.height, std::max(info->minImageCount, kDirectImages));
  const uint32_t imageCount = mayShow ? std::max(info->minImageCount, kDirectImages) : info->minImageCount;
  for (uint32_t n = 0; n < imageCount; ++n) {
    s->images.emplace_back();
    auto &i = s->images.back();
    i.extent = {info->imageExtent.width, info->imageExtent.height, 1};
    if (s->timestampBits && s->timestampPeriod > 0) {
      VkQueryPoolCreateInfo query{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      query.queryType = VK_QUERY_TYPE_TIMESTAMP;
      query.queryCount = 2;
      const auto profileResult = FN(vkCreateQueryPool)(device, &query, nullptr, &i.releaseQueries);
      if (profileResult != VK_SUCCESS) {
        i.releaseQueries = VK_NULL_HANDLE;
        WsiLog("[VEXA][GPU-PROFILE] timestamp allocation unavailable=%d\n", profileResult);
      }
    }
    i.presentFence = std::make_shared<PresentFence>();
    i.presentFence->device = device;
    result = FN(vkCreateFence)(device, &fenceInfo, nullptr, &i.presentFence->fence);
    if (result != VK_SUCCESS)
      break;
    result = FN(vkCreateFence)(device, &fenceInfo, nullptr, &i.acquireFence);
    if (result != VK_SUCCESS)
      break;
    VkCommandBufferAllocateInfo commands{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commands.commandPool = s->pool;
    commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commands.commandBufferCount = 2;
    VkCommandBuffer buffers[2];
    result = FN(vkAllocateCommandBuffers)(device, &commands, buffers);
    if (result != VK_SUCCESS)
      break;
    i.acquireCommand = buffers[0];
    i.releaseCommand = buffers[1];
    AHardwareBuffer_Desc desc{};
    desc.width = info->imageExtent.width;
    desc.height = info->imageExtent.height;
    desc.layers = 1;
    desc.format = 5; // HAL_PIXEL_FORMAT_BGRA_8888: pinned Xlorie expects BGRA content.
    // Xlorie CPU present locks with CPU_READ_OFTEN|CPU_WRITE_OFTEN. That lock
    // is legal only when allocate included the same bits. Default stays GPU-only.
    uint64_t usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                     AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    const char *cpuPresentEnv = std::getenv("VEXA_X11_CPU_PRESENT");
    const bool cpuPresent = cpuPresentEnv && std::strcmp(cpuPresentEnv, "1") == 0;
    if (cpuPresent)
      usage |= static_cast<uint64_t>(AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN) |
               static_cast<uint64_t>(AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN);
    desc.usage = usage;
    const int allocRc = AHardwareBuffer_allocate(&desc, &i.buffer);
    WsiLog(
                 "[VEXA][X11-WSI] ahb image=%u cpuPresent=%d usage=0x%llx alloc=%d\n",
                 n, cpuPresent ? 1 : 0, static_cast<unsigned long long>(desc.usage), allocRc);
    if (allocRc) {
      result = Fail("AHB allocation failed", VK_ERROR_OUT_OF_DEVICE_MEMORY);
      break;
    }
    VkAndroidHardwareBufferFormatPropertiesANDROID formatProperties{
        VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID props{
        VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    props.pNext = &formatProperties;
    result = ahb(device, i.buffer, &props);
    if (result != VK_SUCCESS)
      break;
    VkExternalMemoryImageCreateInfo ext{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = info->imageFormat;
    // AHB stores BGRA bytes, matching the pinned Xlorie presentation contract.
    // UNORM and sRGB are views of that pair. DXVK keeps
    // the swapchain format UNORM and sets MUTABLE_FORMAT; the format list is
    // checked and then ignored.
    const bool bgra = image.format == VK_FORMAT_B8G8R8A8_UNORM ||
                      image.format == VK_FORMAT_B8G8R8A8_SRGB;
    const bool rgba = image.format == VK_FORMAT_R8G8B8A8_UNORM;
    // Its frames can also go to Android without the X server (direct_present.h).
    const bool direct = mayShow && rgba;
    // Shared buffers are not allocated for compute writes, which Wine's scaler uses.
    const bool copyTransport = formatProperties.format == VK_FORMAT_R8G8B8A8_UNORM
        ? bgra || direct || (info->imageUsage & VK_IMAGE_USAGE_STORAGE_BIT)
        : rgba && formatProperties.format == VK_FORMAT_B8G8R8A8_UNORM;
    if (copyTransport) {
      image.format = formatProperties.format;
    } else if ((bgra || rgba) && formatProperties.format == (rgba ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM) &&
        (image.format == VK_FORMAT_B8G8R8A8_SRGB ||
         (info->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR)))
      image.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    else if (formatProperties.format != image.format) {
      WsiLog("[VEXA][X11-WSI] AHB format mismatch requested=%u native=%u flags=0x%x usage=0x%x\n",
             image.format, formatProperties.format, info->flags, info->imageUsage);
      result = VK_ERROR_FORMAT_NOT_SUPPORTED;
      break;
    }
    image.extent = {desc.width, desc.height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = copyTransport ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : info->imageUsage;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    result = FN(vkCreateImage)(device, &image, nullptr, &i.image);
    if (result != VK_SUCCESS) {
      WsiLog("[VEXA][X11-WSI] vkCreateImage failed=%d format=%u native=%u flags=0x%x usage=0x%x\n",
             result, image.format, formatProperties.format, image.flags, image.usage);
      break;
    }
    VkImportAndroidHardwareBufferInfoANDROID import{
        VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
    import.buffer = i.buffer;
    VkMemoryDedicatedAllocateInfo dedicated{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &import};
    dedicated.image = i.image;
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                               &dedicated};
    alloc.allocationSize = props.allocationSize;
    if (!props.memoryTypeBits) {
      result = VK_ERROR_FORMAT_NOT_SUPPORTED;
      break;
    }
    alloc.memoryTypeIndex = __builtin_ctz(props.memoryTypeBits);
    result = FN(vkAllocateMemory)(device, &alloc, nullptr, &i.memory);
    if (result != VK_SUCCESS)
      break;
    result = FN(vkBindImageMemory)(device, i.image, i.memory, 0);
    if (result != VK_SUCCESS)
      break;
    if (copyTransport) {
      i.transportImage = std::exchange(i.image, VK_NULL_HANDLE);
      i.transportMemory = std::exchange(i.memory, VK_NULL_HANDLE);
      i.extent = image.extent;
      image.pNext = nullptr;
      image.format = info->imageFormat;
      image.flags = (info->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR)
          ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
      image.usage = info->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
      auto createLocal = [&](VkImage &handle, VkDeviceMemory &memory) {
        auto rc = FN(vkCreateImage)(device, &image, nullptr, &handle);
        if (rc != VK_SUCCESS) return rc;
        VkMemoryRequirements requirements{};
        FN(vkGetImageMemoryRequirements)(device, handle, &requirements);
        if (!requirements.memoryTypeBits) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        VkMemoryAllocateInfo local{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        local.allocationSize = requirements.size;
        local.memoryTypeIndex = __builtin_ctz(requirements.memoryTypeBits);
        rc = FN(vkAllocateMemory)(device, &local, nullptr, &memory);
        return rc == VK_SUCCESS ? FN(vkBindImageMemory)(device, handle, memory, 0) : rc;
      };
      // A buffer Android's compositor takes, and the commands that draw the frame into it.
      auto createShown = [&] {
        AHardwareBuffer_Desc wanted{};
        wanted.width = desc.height; // turned, see quarter_turn.h
        wanted.height = desc.width;
        wanted.layers = 1;
        wanted.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        wanted.usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
        if (AHardwareBuffer_allocate(&wanted, &i.shown)) { i.shown = nullptr; return false; }
        VkAndroidHardwareBufferFormatPropertiesANDROID native{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
        VkAndroidHardwareBufferPropertiesANDROID memory{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
        memory.pNext = &native;
        if (ahb(device, i.shown, &memory) != VK_SUCCESS || native.format != VK_FORMAT_R8G8B8A8_UNORM || !memory.memoryTypeBits) return false;
        VkImageCreateInfo create = image;
        create.pNext = &ext;
        create.flags = 0;
        create.extent = {wanted.width, wanted.height, 1};
        create.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (FN(vkCreateImage)(device, &create, nullptr, &i.shownImage) != VK_SUCCESS) return false;
        VkImportAndroidHardwareBufferInfoANDROID from{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
        from.buffer = i.shown;
        VkMemoryDedicatedAllocateInfo whole{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &from};
        whole.image = i.shownImage;
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &whole};
        allocate.allocationSize = memory.allocationSize;
        allocate.memoryTypeIndex = __builtin_ctz(memory.memoryTypeBits);
        if (FN(vkAllocateMemory)(device, &allocate, nullptr, &i.shownMemory) != VK_SUCCESS ||
            FN(vkBindImageMemory)(device, i.shownImage, i.shownMemory, 0) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo one{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        one.commandPool = s->pool;
        one.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        one.commandBufferCount = 1;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if (FN(vkAllocateCommandBuffers)(device, &one, &i.directCommand) != VK_SUCCESS ||
            FN(vkBeginCommandBuffer)(i.directCommand, &begin) != VK_SUCCESS ||
            !s->turn.Record(i.directCommand, i.image, i.shownImage)) return false;
        // Hands the buffer over. It is not taken back: the next frame does not need what is in it.
        VkImageMemoryBarrier give{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        give.image = i.shownImage;
        give.oldLayout = give.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        give.srcQueueFamilyIndex = s->family;
        give.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
        give.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        give.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        FN(vkCmdPipelineBarrier)(i.directCommand, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &give);
        return FN(vkEndCommandBuffer)(i.directCommand) == VK_SUCCESS;
      };
      if (direct) image.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
      result = createLocal(i.image, i.memory);
      // Without it the frames go through the X server, see DirectRoute::able. What was made stays
      // until the swapchain goes: the command buffer refers to it.
      if (result == VK_SUCCESS && direct && !createShown()) {
        WsiLog("[VEXA][X11-WSI] no buffer for Android for image=%u\n", n);
        i.directCommand = {};
        if (i.shown) AHardwareBuffer_release(std::exchange(i.shown, nullptr));
      }
      if (result != VK_SUCCESS) break;
      if (info->imageFormat == VK_FORMAT_B8G8R8A8_SRGB) {
        image.format = VK_FORMAT_B8G8R8A8_UNORM;
        image.flags = 0;
        image.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        result = createLocal(i.unormImage, i.unormMemory);
        if (result != VK_SUCCESS) break;
      }
      WsiLog("[VEXA][X11-WSI] the X server gets a converted copy of image=%u%s\n", n, i.shown ? ", Android a turned one" : "");
    }
    if (!s->connection.ImportHardwareBuffer(s->window, desc.width, desc.height,
                                            i.buffer, i.pixmap, error)) {
      result = Fail(error.c_str(), VK_ERROR_SURFACE_LOST_KHR);
      break;
    }
  }
  if (result != VK_SUCCESS) {
    Cleanup(*s);
    return result;
  }
  s->wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (s->wakeFd < 0) {
    Cleanup(*s);
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  try {
    s->worker = std::thread(PresentWorker, std::ref(*s));
  } catch (const std::system_error &) {
    Cleanup(*s);
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  *out = Handle<VkSwapchainKHR>(s.get());
  {
    std::lock_guard lock(mutex);
    chains.emplace(*out, std::move(s));
  }
  return VK_SUCCESS;
}
VkImageLayout Layout(VkImageLayout v) {
  return v == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_IMAGE_LAYOUT_GENERAL : v;
}
VkResult RenderPass(VkDevice d, const VkRenderPassCreateInfo *info,
                    const VkAllocationCallbacks *, VkRenderPass *out) {
  if (!info)
    return VK_ERROR_INITIALIZATION_FAILED;
  auto copy = *info;
  std::vector<VkAttachmentDescription> a;
  if (info->attachmentCount)
    a.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
  for (auto &v : a) {
    v.initialLayout = Layout(v.initialLayout);
    v.finalLayout = Layout(v.finalLayout);
  }
  copy.pAttachments = a.data();
  return FN(vkCreateRenderPass)(d, &copy, nullptr, out);
}
void Barrier(VkCommandBuffer b, VkPipelineStageFlags src,
             VkPipelineStageFlags dst, VkDependencyFlags dep, uint32_t nm,
             const VkMemoryBarrier *m, uint32_t nb,
             const VkBufferMemoryBarrier *buffers, uint32_t ni,
             const VkImageMemoryBarrier *images) {
  std::vector<VkImageMemoryBarrier> v;
  if (ni)
    v.assign(images, images + ni);
  for (auto &i : v) {
    i.oldLayout = Layout(i.oldLayout);
    i.newLayout = Layout(i.newLayout);
  }
  FN(vkCmdPipelineBarrier)(b, src, dst, dep, nm, m, nb, buffers, ni, v.data());
}
void RegisterDevice(VkPhysicalDevice p, VkDevice d,
                    const VkDeviceCreateInfo *info) {
  uint32_t n = 0;
  FN(vkGetPhysicalDeviceQueueFamilyProperties)(p, &n, nullptr);
  std::vector<VkQueueFamilyProperties> q(n);
  FN(vkGetPhysicalDeviceQueueFamilyProperties)(p, &n, q.data());
  std::lock_guard lock(mutex);
  for (uint32_t i = 0; i < info->queueCreateInfoCount; ++i) {
    const auto &created = info->pQueueCreateInfos[i];
    auto f = created.queueFamilyIndex;
    for (uint32_t index = 0; index < created.queueCount; ++index) {
      VkQueue queue{};
      if (created.flags) {
        VkDeviceQueueInfo2 query{VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2};
        query.flags = created.flags;
        query.queueFamilyIndex = f;
        query.queueIndex = index;
        auto get = FN(vkGetDeviceQueue2);
        if (get) get(d, &query, &queue);
      } else FN(vkGetDeviceQueue)(d, f, index, &queue);
      if (queue) {
        auto state = Queue(queue);
        std::lock_guard lock(queuesMutex);
        state->device = d;
      }
    }
    if (!created.flags && !deviceFamilies.count(d) && f < n &&
        (q[f].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
      deviceFamilies[d] = f;
      if (GpuProfileEnabled() && q[f].timestampValidBits) {
        VkPhysicalDeviceProperties properties{};
        FN(vkGetPhysicalDeviceProperties)(p, &properties);
        deviceTimestamps[d] = {properties.limits.timestampPeriod, q[f].timestampValidBits};
      }
    }
  }
}
void DestroyDevice(VkDevice device, const VkAllocationCallbacks *alloc) {
  {
    std::lock_guard lock(mutex);
    deviceFamilies.erase(device);
    deviceTimestamps.erase(device);
  }
  {
    std::lock_guard lock(queuesMutex);
    for (auto it = queues.begin(); it != queues.end();)
      if (it->second->device == device) it = queues.erase(it);
      else ++it;
  }
  FN(vkDestroyDevice)(device, alloc);
}
void DestroySwapchain(VkDevice, VkSwapchainKHR chain,
                      const VkAllocationCallbacks *) {
  std::shared_ptr<Swapchain> s;
  {
    std::lock_guard lock(mutex);
    auto it = chains.find(chain);
    if (it == chains.end()) return;
    s = std::move(it->second);
    chains.erase(it);
  }
  {
    std::lock_guard lock(s->stateMutex);
    s->destroyed = true;
    s->changed.notify_all();
  }
  Wake(*s);
  if (s->worker.joinable()) s->worker.join();
  Cleanup(*s);
}
VkResult Images(VkDevice, VkSwapchainKHR chain, uint32_t *n, VkImage *out) {
  std::lock_guard lock(mutex);
  auto it = chains.find(chain);
  if (it == chains.end())
    return VK_ERROR_OUT_OF_DATE_KHR;
  std::vector<VkImage> v;
  for (auto &i : it->second->images)
    v.push_back(i.image);
  return Enumerate(v, n, out);
}
#ifndef VEXA_PACED_BY_LOADER
// The time frames waited for a free image, which is the display's doing and not work.
std::atomic<int64_t> displayWaitNs{0};
// Keeps the threads that make frames from being scheduled at the lowest clocks. Dead Cells'
// D3D thread ran at 0.55 GHz while the game waited for it.
void HintFrame() {
  static const double rate = [] { const char *v = std::getenv("VEXA_REFRESH_RATE"); return v ? std::atof(v) : 0.0; }();
  if (rate < 20) return;
  static std::mutex hintMutex;
  static Vexa::X11::PerformanceHints hints;
  static std::chrono::steady_clock::time_point previous{};
  std::lock_guard lock(hintMutex);
  const auto now = std::chrono::steady_clock::now();
  const std::chrono::nanoseconds waited(displayWaitNs.exchange(0));
  if (previous.time_since_epoch().count()) hints.Frame(now - previous - waited, rate);
  previous = now;
}
#endif
VkResult Acquire(VkDevice device, VkSwapchainKHR chain, uint64_t timeout,
                 VkSemaphore semaphore, VkFence fence, uint32_t *out) {
  std::shared_ptr<Swapchain> owner;
  {
    std::lock_guard lock(mutex);
    auto it = chains.find(chain);
    if (it == chains.end() || !out || it->second->device != device)
      return VK_ERROR_OUT_OF_DATE_KHR;
    owner = it->second;
  }
  auto &s = *owner;
  const auto callStart = GpuProfileEnabled() ? std::chrono::steady_clock::now()
                                           : std::chrono::steady_clock::time_point{};
  std::unique_lock lock(s.stateMutex);
  struct AcquireProfile {
    Swapchain &s; std::chrono::steady_clock::time_point start;
    ~AcquireProfile() { CpuProfile(s, s.acquireCpu, "acquire-call", start); }
  } profile{s, callStart};
  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now();
  const auto maxNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::time_point::max() - now).count();
  const auto deadline = timeout == UINT64_MAX || timeout >= uint64_t(maxNs)
      ? Clock::time_point::max() : now + std::chrono::nanoseconds(timeout);
  for (;;) {
    if (s.destroyed || s.retired) return VK_ERROR_OUT_OF_DATE_KHR;
    if (s.deferredError != VK_SUCCESS) return s.deferredError;
    for (uint32_t n = 0; n < s.images.size(); ++n) {
      auto &i = s.images[n];
      if (i.acquired || i.pending || i.busy)
        continue;
      auto ownership = Ownership(s, i, true);
      if (ownership != VK_SUCCESS)
        return ownership;
      VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      submit.commandBufferCount = 1;
      submit.pCommandBuffers = &i.acquireCommand;
      // When a caller fence is supplied, signal both caller primitives in
      // the trailing batch. A failed marker must not leave its semaphore
      // signaled even though Acquire returned an error.
      submit.signalSemaphoreCount = semaphore && !fence ? 1 : 0;
      submit.pSignalSemaphores = &semaphore;
      auto queue = Queue(s.queue);
      std::lock_guard queueLock(queue->mutex);
      auto result = FN(vkResetFences)(device, 1, &i.acquireFence);
      if (result == VK_SUCCESS) {
        // Reset has removed the previous completion. If Submit fails there
        // is no outstanding use to wait for during swapchain destruction.
        i.acquireSubmitted = false;
        result = FN(vkQueueSubmit)(s.queue, 1, &submit, i.acquireFence);
      }
      if (result != VK_SUCCESS) {
        LatchError(s, result);
        return result;
      }
      i.acquireSubmitted = true;
      if (SyncTraceOn()) {
        SyncKind kind("acquire");
        SyncImages image(n);
        LogSubmitInfo(s.queue, i.acquireFence, &submit);
      }
      // A private fence tracks command-buffer lifetime even if the caller
      // destroys/reuses its fence before destroying this swapchain.
      if (fence) {
        VkSubmitInfo signal{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        signal.signalSemaphoreCount = semaphore ? 1 : 0;
        signal.pSignalSemaphores = &semaphore;
        result = FN(vkQueueSubmit)(s.queue, 1, &signal, fence);
        if (result != VK_SUCCESS) {
          LatchError(s, result);
          return result;
        }
        if (SyncTraceOn()) {
          SyncKind kind("acquire-marker");
          SyncImages image(n);
          LogSubmitInfo(s.queue, fence, &signal);
        }
      }
      i.acquired = true;
      i.initialized = true;
      *out = n;
      return VK_SUCCESS;
    }
    if (!timeout) return VK_NOT_READY;
    if (SyncTraceOn() || GpuProfileEnabled()) {
      static std::atomic<uint32_t> waits{0};
      if (waits.fetch_add(1) < 40) {
        std::string state;
        for (auto &i : s.images) { state += i.pending ? 'P' : '-'; state += i.busy ? 'B' : '-'; state += i.acquired ? 'A' : '-'; state += ' '; }
        WsiLog( "[VEXA][X11-WSI] acquire waiting jobs=%zu images=%s\n", s.jobs.size(), state.c_str());
      }
    }
#ifndef VEXA_PACED_BY_LOADER
    struct DisplayWait {
      Clock::time_point start = Clock::now();
      ~DisplayWait() { displayWaitNs += std::chrono::nanoseconds(Clock::now() - start).count(); }
    } displayWait;
#endif
    if (deadline == Clock::time_point::max()) s.changed.wait(lock);
    else if (s.changed.wait_until(lock, deadline) == std::cv_status::timeout) {
      // Recheck state at the deadline: an IdleNotify may have raced expiry.
      if (s.deferredError != VK_SUCCESS) return s.deferredError;
      if (s.destroyed || s.retired) return VK_ERROR_OUT_OF_DATE_KHR;
      const bool available = std::any_of(s.images.begin(), s.images.end(),
          [](const Image &i) { return !i.acquired && !i.pending && !i.busy; });
      if (!available) return VK_TIMEOUT;
    }
  }
}
VkResult AllowPresentMode(const void *next) {
  for (auto s = reinterpret_cast<const VkBaseInStructure *>(next); s;
       s = s->pNext)
    if (s->sType != VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_EXT)
      return RejectSType(s->sType);
  return VK_SUCCESS;
}
VkResult WriteFifoModes(VkSurfacePresentModeCompatibilityEXT *compat) {
  constexpr uint32_t kCount = 1;
  if (!compat->pPresentModes) {
    compat->presentModeCount = kCount;
    return VK_SUCCESS;
  }
  const uint32_t written = compat->presentModeCount ? 1u : 0u;
  if (written) compat->pPresentModes[0] = VK_PRESENT_MODE_FIFO_KHR;
  compat->presentModeCount = written;
  return written < kCount ? VK_INCOMPLETE : VK_SUCCESS;
}
VkResult Acquire2(VkDevice device, const VkAcquireNextImageInfoKHR *info,
                  uint32_t *out) {
  if (!info || info->sType != VK_STRUCTURE_TYPE_ACQUIRE_NEXT_IMAGE_INFO_KHR)
    return RejectValue("sType", info ? info->sType : 0);
  if (info->deviceMask != 1) return RejectValue("deviceMask", info->deviceMask);
  for (auto s = reinterpret_cast<const VkBaseInStructure *>(info->pNext); s;
       s = s->pNext)
    return RejectSType(s->sType);
  return Acquire(device, info->swapchain, info->timeout, info->semaphore,
                 info->fence, out);
}
VkResult Caps2(VkPhysicalDevice physicalDevice,
               const VkPhysicalDeviceSurfaceInfo2KHR *info,
               VkSurfaceCapabilities2KHR *out) {
  if (!info || !out ||
      info->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR ||
      out->sType != VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR)
    return VK_ERROR_INITIALIZATION_FAILED;
  if (const VkResult bad = AllowPresentMode(info->pNext)) return bad;
  for (auto s = reinterpret_cast<const VkBaseOutStructure *>(out->pNext); s;
       s = s->pNext)
    if (s->sType != VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_EXT)
      return RejectSType(s->sType);
  const VkResult caps =
      Caps(physicalDevice, info->surface, &out->surfaceCapabilities);
  if (caps != VK_SUCCESS) return caps;
  VkResult result = VK_SUCCESS;
  for (auto s = reinterpret_cast<VkBaseOutStructure *>(out->pNext); s;
       s = s->pNext) {
    if (s->sType != VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_EXT)
      continue;
    const VkResult wrote = WriteFifoModes(
        reinterpret_cast<VkSurfacePresentModeCompatibilityEXT *>(s));
    if (wrote != VK_SUCCESS) result = wrote;
  }
  return result;
}
VkResult Formats2(VkPhysicalDevice,
                  const VkPhysicalDeviceSurfaceInfo2KHR *info, uint32_t *count,
                  VkSurfaceFormat2KHR *out) {
  if (!info || !count ||
      info->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR)
    return VK_ERROR_INITIALIZATION_FAILED;
  if (const VkResult bad = AllowPresentMode(info->pNext)) return bad;
  std::lock_guard lock(mutex);
  if (!surfaces.count(info->surface))
    return VK_ERROR_SURFACE_LOST_KHR;
  constexpr VkSurfaceFormatKHR formats[] = {
      {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
      {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
  if (!out) {
    *count = std::size(formats);
    return VK_SUCCESS;
  }
  uint32_t written = std::min(*count, uint32_t(std::size(formats)));
  for (uint32_t n = 0; n < written; ++n) {
    if (out[n].sType != VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR)
      return VK_ERROR_INITIALIZATION_FAILED;
    if (out[n].pNext)
      return RejectSType(
          reinterpret_cast<const VkBaseInStructure *>(out[n].pNext)->sType);
    out[n].surfaceFormat = formats[n];
  }
  *count = written;
  return written < std::size(formats) ? VK_INCOMPLETE : VK_SUCCESS;
}
struct PresentExtras {
  const VkSwapchainPresentModeInfoEXT *modes = nullptr;
  const VkSwapchainPresentFenceInfoEXT *fences = nullptr;
  VkStructureType unknown{};
  bool bad = false;
};
PresentExtras ReadPresentExtras(const void *next) {
  PresentExtras out;
  for (auto s = reinterpret_cast<const VkBaseInStructure *>(next); s;
       s = s->pNext) {
    if (s->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT)
      out.fences = reinterpret_cast<const VkSwapchainPresentFenceInfoEXT *>(s);
    else if (s->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT)
      out.modes = reinterpret_cast<const VkSwapchainPresentModeInfoEXT *>(s);
    else if (!out.bad) {
      out.bad = true;
      out.unknown = s->sType;
    }
  }
  return out;
}
bool PresentFencesMatch(const VkPresentInfoKHR *info, const PresentExtras &ex) {
  return ex.fences && ex.fences->pFences &&
         ex.fences->swapchainCount == info->swapchainCount;
}
VkResult CheckPresentExtras(const VkPresentInfoKHR *info,
                            const PresentExtras &ex) {
  if (ex.bad) return RejectSType(ex.unknown);
  if (ex.modes) {
    if (ex.modes->swapchainCount != info->swapchainCount)
      return RejectValue("swapchainCount", ex.modes->swapchainCount);
    if (ex.modes->swapchainCount && !ex.modes->pPresentModes)
      return Reject("presentMode");
  }
  if (ex.fences) {
    if (ex.fences->swapchainCount != info->swapchainCount)
      return RejectValue("swapchainCount", ex.fences->swapchainCount);
    if (ex.fences->swapchainCount && !ex.fences->pFences)
      return Reject("pFences");
  }
  return VK_SUCCESS;
}
// Scratch allocations are amortized per presenting thread. The local fallback
// also makes a recursive driver callback safe; no shared scratch crosses threads.
struct PresentScratch {
  bool active = false;
  std::vector<VkPipelineStageFlags> stages;
  std::vector<VkCommandBuffer> commands;
  std::vector<std::tuple<Swapchain *, uint32_t, uint32_t, VkFence>> accepted;
  std::vector<std::shared_ptr<Swapchain>> owners;
  std::vector<Swapchain *> lockedChains;
  std::vector<std::unique_lock<std::mutex>> chainLocks;
  std::vector<VkResult> slot;
  std::vector<char> take;
  void Clear() {
    chainLocks.clear(); // Unlock before releasing ownership.
    owners.clear(); lockedChains.clear(); commands.clear(); accepted.clear();
    stages.clear(); slot.clear(); take.clear(); active = false;
  }
};
VkResult Present(VkQueue queue, const VkPresentInfoKHR *info) {
  const auto callStart = GpuProfileEnabled() ? std::chrono::steady_clock::now()
                                           : std::chrono::steady_clock::time_point{};
  if (!info)
    return Fail("Invalid Present arguments", VK_ERROR_INITIALIZATION_FAILED);
#ifndef VEXA_PACED_BY_LOADER
  HintFrame();
#endif
  const PresentExtras ex = ReadPresentExtras(info->pNext);
  auto signalAll = [&](VkResult code) {
    if (!PresentFencesMatch(info, ex) || !PresentSignalsFence(code)) return;
    for (uint32_t n = 0; n < info->swapchainCount; ++n)
      SignalPresentFence(queue, ex.fences->pFences[n]);
  };
  if (const VkResult bad = CheckPresentExtras(info, ex)) {
    signalAll(bad);
    return bad;
  }
  if (!info->swapchainCount || !info->pSwapchains || !info->pImageIndices ||
      (info->waitSemaphoreCount && !info->pWaitSemaphores)) {
    signalAll(VK_ERROR_INITIALIZATION_FAILED);
    return Fail("Invalid Present arguments", VK_ERROR_INITIALIZATION_FAILED);
  }
  thread_local PresentScratch reusable;
  PresentScratch fallback;
  auto &scratch = reusable.active ? fallback : reusable;
  scratch.active = true;
  struct ResetScratch { PresentScratch &s; ~ResetScratch() { s.Clear(); } } reset{scratch};
  auto &stages = scratch.stages;
  stages.assign(info->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  // Phase 1: validate each entry and record its release command. Validation
  // results are written to pResults immediately; the X11 handoff happens later
  // on the worker and deferred errors surface on the next Acquire/Present.
  auto &commands = scratch.commands;
  auto &accepted = scratch.accepted;
  auto &owners = scratch.owners;
  auto &lockedChains = scratch.lockedChains;
  auto &chainLocks = scratch.chainLocks;
  auto &slot = scratch.slot;
  auto &take = scratch.take;
  slot.assign(info->swapchainCount, VK_ERROR_OUT_OF_DATE_KHR);
  take.assign(info->swapchainCount, 0);
  owners.resize(info->swapchainCount);
  {
    std::lock_guard registryLock(mutex);
    for (uint32_t n = 0; n < info->swapchainCount; ++n) {
      auto it = chains.find(info->pSwapchains[n]);
      if (it != chains.end()) owners[n] = it->second;
    }
  }
  // Retain lifetime, then lock in a stable order outside the registry. Multiple
  // queues presenting overlapping chain lists must not invert state locks.
  for (const auto &owner : owners) if (owner) lockedChains.push_back(owner.get());
  std::sort(lockedChains.begin(), lockedChains.end(), std::less<Swapchain *>{});
  if (std::adjacent_find(lockedChains.begin(), lockedChains.end()) != lockedChains.end()) {
    signalAll(VK_ERROR_INITIALIZATION_FAILED);
    return Fail("Duplicate present swapchain", VK_ERROR_INITIALIZATION_FAILED);
  }
  for (auto *chain : lockedChains) chainLocks.emplace_back(chain->stateMutex);
  VkResult result = VK_SUCCESS;
  for (uint32_t n = 0; n < info->swapchainCount; ++n) {
    VkResult r = VK_ERROR_OUT_OF_DATE_KHR;
    if (ex.modes && ex.modes->pPresentModes[n] != VK_PRESENT_MODE_FIFO_KHR) {
      r = RejectValue("presentMode", ex.modes->pPresentModes[n]);
    } else {
      if (owners[n]) {
        auto &s = *owners[n];
        uint32_t index = info->pImageIndices[n];
        if (s.deferredError != VK_SUCCESS) {
          r = s.deferredError;
        } else if (s.destroyed) {
          r = VK_ERROR_OUT_OF_DATE_KHR;
        } else if (queue != s.queue || index >= s.images.size() ||
                   !s.images[index].acquired || s.images[index].pending) {
          r = Fail("Present queue/image not acquired by this swapchain");
        } else {
          auto &image = s.images[index];
          image.forDirect = image.directCommand && (s.direct || image.withX);
          r = image.forDirect ? VK_SUCCESS : Ownership(s, image, false);
          if (r == VK_SUCCESS) {
            commands.push_back(image.forDirect ? image.directCommand : image.releaseCommand);
            const VkFence guest =
                ex.fences ? ex.fences->pFences[n] : VK_NULL_HANDLE;
            accepted.emplace_back(&s, index, n, guest);
            take[n] = 1;
          }
        }
      }
    }
    slot[n] = r;
    if (info->pResults)
      info->pResults[n] = r;
    result = Vexa::X11::MergePresentResult(result, r);
  }
  auto signalUntaken = [&](VkResult acceptedCode, bool failedSubmit) {
    if (!ex.fences) return;
    for (uint32_t n = 0; n < info->swapchainCount; ++n) {
      if (take[n] && !failedSubmit) continue;
      const VkResult code = take[n] ? acceptedCode : slot[n];
      if (PresentSignalsFence(code))
        SignalPresentFence(queue, ex.fences->pFences[n]);
    }
  };
  if (accepted.empty()) {
    const bool mustWait = std::any_of(slot.begin(), slot.end(), [](VkResult code) {
      return code == VK_ERROR_OUT_OF_DATE_KHR || code == VK_ERROR_SURFACE_LOST_KHR;
    });
    if (mustWait && info->waitSemaphoreCount) {
      SyncKind kind("present-wait");
      VkSubmitInfo wait{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      wait.waitSemaphoreCount = info->waitSemaphoreCount;
      wait.pWaitSemaphores = info->pWaitSemaphores;
      wait.pWaitDstStageMask = stages.data();
      const VkResult submitted = Submit(queue, 1, &wait, VK_NULL_HANDLE);
      if (submitted != VK_SUCCESS) return submitted;
    }
    signalUntaken(VK_SUCCESS, false);
    return result;
  }
  // Phase 2: one submission for every accepted image. A single submit consumes
  // the caller's wait semaphores exactly once, which binary semaphores
  // require, and keeps VkQueue ordering on the caller's thread.
  const VkDevice device = std::get<0>(accepted.front())->device;
  std::shared_ptr<PresentFence> completion;
  VkResult r;
  if (accepted.size() == 1) {
    completion =
        std::get<0>(accepted.front())->images[std::get<1>(accepted.front())]
            .presentFence;
    r = FN(vkResetFences)(device, 1, &completion->fence);
  } else {
    completion = std::make_shared<PresentFence>();
    completion->device = device;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    r = FN(vkCreateFence)(device, &fi, nullptr, &completion->fence);
  }
  if (r == VK_SUCCESS) {
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = commands.size();
    submit.pCommandBuffers = commands.data();
    submit.waitSemaphoreCount = info->waitSemaphoreCount;
    submit.pWaitSemaphores = info->pWaitSemaphores;
    submit.pWaitDstStageMask = stages.data();
    uint32_t ids[8]{};
    uint32_t idCount = 0;
    for (const auto &a : accepted) {
      if (idCount >= 8)
        break;
      ids[idCount++] = std::get<1>(a);
    }
    SyncKind kind("release");
    SyncImages images(ids, idCount);
    r = Submit(queue, 1, &submit, completion->fence);
  }
  if (r != VK_SUCCESS) {
    // A submission failure applies to every accepted entry. The images stay
    // acquired so the caller can retry presenting them. Device-lost and OOM
    // leave the caller fences unsignaled; any other result still signals.
    if (info->pResults)
      for (auto &a : accepted)
        info->pResults[std::get<2>(a)] = r;
    if (r == VK_ERROR_DEVICE_LOST)
      for (auto &a : accepted) LatchError(*std::get<0>(a), r);
    signalUntaken(r, true);
    return r;
  }
  // Phase 3: mark and enqueue. Serials are assigned here so the worker FIFO
  // preserves each swapchain's order. Shared completion owns a multi-image
  // submission's fence until every affected worker has finished waiting.
  for (auto &a : accepted) {
    auto &s = *std::get<0>(a);
    const uint32_t index = std::get<1>(a);
    auto &i = s.images[index];
    // Layout transitions become persistent only when the submit succeeded.
    // A failed first release must retry UNDEFINED for the unorm staging image.
    if (i.unormImage && !i.forDirect) i.unormInitialized = true;
    i.acquired = false;
    i.pending = true;
    const uint32_t serial = ++s.serial;
    if (SyncRingOn()) {
      std::lock_guard lock(syncMutex);
      SyncEvent event{};
      event.seq = lastSyncSeq;
      event.kind = "enqueued";
      event.tid = SyncTid();
      event.serial = serial;
      event.imageCount = 1;
      event.images[0] = index;
      SyncRingPush(event);
    } else if (SyncTraceOn()) {
      WsiLog("[VEXA][X11-WSI] sync seq=%llu kind=enqueued image=%u serial=%u\n",
             static_cast<unsigned long long>(lastSyncSeq), index, serial);
    }
    CpuProfile(s, s.presentCpu, "present-call-to-enqueue", callStart);
    s.jobs.push_back({completion, index, serial, std::get<3>(a),
                      std::chrono::steady_clock::now()});
    Wake(s);
  }
  signalUntaken(VK_SUCCESS, false);
  return result;
}
} // namespace
extern "C" void *Vexa_X11VulkanGetProcAddr(const char *name) {
#define ENTRY(n, f)                                                            \
  if (!strcmp(name, n))                                                        \
  return reinterpret_cast<void *>(f)
  ENTRY("vkAcquireNextImage2KHR", Acquire2);
  ENTRY("vkGetPhysicalDeviceSurfaceCapabilities2KHR", Caps2);
  ENTRY("vkGetPhysicalDeviceSurfaceFormats2KHR", Formats2);
  ENTRY("VexaRegisterX11Device", RegisterDevice);
  ENTRY("vkCreateRenderPass", RenderPass);
  ENTRY("vkCmdPipelineBarrier", Barrier);
  ENTRY("VexaCreateX11Surface", CreateSurface);
  ENTRY("vkDestroySurfaceKHR", DestroySurface);
  ENTRY("vkGetPhysicalDeviceSurfaceSupportKHR", Support);
  ENTRY("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", Caps);
  ENTRY("vkGetPhysicalDeviceSurfaceFormatsKHR", Formats);
  ENTRY("vkGetPhysicalDeviceSurfacePresentModesKHR", Modes);
  ENTRY("vkCreateSwapchainKHR", CreateSwapchain);
  ENTRY("vkDestroySwapchainKHR", DestroySwapchain);
  ENTRY("vkGetSwapchainImagesKHR", Images);
  ENTRY("vkAcquireNextImageKHR", Acquire);
  ENTRY("vkQueuePresentKHR", Present);
  ENTRY("vkCreateSemaphore", CreateSemaphore);
  ENTRY("vkDestroySemaphore", DestroySemaphore);
  ENTRY("vkQueueSubmit", Submit);
  ENTRY("vkQueueSubmit2", Submit2);
  ENTRY("vkQueueSubmit2KHR", Submit2KHR);
  ENTRY("vkQueueBindSparse", BindSparse);
  ENTRY("vkQueueWaitIdle", QueueIdle);
  ENTRY("vkDeviceWaitIdle", DeviceIdle);
  ENTRY("vkDestroyDevice", DestroyDevice);
  return nullptr;
}
