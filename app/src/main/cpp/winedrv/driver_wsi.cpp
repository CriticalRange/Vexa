#define VK_USE_PLATFORM_ANDROID_KHR
#include "driver_wsi.h"
#include "../runtime/frame_counter.h"
#include "../x11/quarter_turn.h"
#include "../x11/vulkan_wsi.h"
#include "pixel_stream.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <optional>
#include <sys/eventfd.h>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

#include "../x11/present_result.h"

namespace {
// stderr is a file that stdio would buffer, and a game that hangs is killed.
void Log(const char *format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fflush(stderr);
}

PFN_vkVoidFunction Load(const char *name) {
    // The full path: our own library carries the same name.
    static void *library = dlopen("/system/lib64/libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    return library ? reinterpret_cast<PFN_vkVoidFunction>(dlsym(library, name)) : nullptr;
}
#define VK(name) ([] { static const auto function = reinterpret_cast<PFN_##name>(Load(#name)); return function; }())

// The one for X11 surfaces. Submits go through it too: it lets one thread at a time use a queue.
template <class T> T Other(const char *name) { return reinterpret_cast<T>(Vexa_X11VulkanGetProcAddr(name)); }
#define OTHER(name) ([] { static const auto function = Other<PFN_##name>(#name); return function; }())

// Android holds a frame for about 30 ms, from before it is on the screen until the next one is.
constexpr uint32_t kImages = 6;
static_assert(kImages <= VEXA_WIRE_MAX_BUFFERS);

constexpr VkSurfaceFormatKHR kFormats[] = {
    {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, {VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};

VkFormat WithoutSrgb(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB ? VK_FORMAT_B8G8R8A8_UNORM : format == VK_FORMAT_R8G8B8A8_SRGB ? VK_FORMAT_R8G8B8A8_UNORM : format;
}

struct Surface {
    uint64_t id;
};

struct Image {
    VkImage image{}; // the game's
    VkDeviceMemory memory{};
    AHardwareBuffer *shown = nullptr; // what Android gets, turned by a quarter (quarter_turn.h)
    VkImage shownImage{};
    VkDeviceMemory shownMemory{};
    VkCommandBuffer turn{};
    VkFence turned{};
    bool acquired = false;
    bool pending = false; // from the present until Android has given it back
};

struct Swapchain {
    VkDevice device{};
    uint64_t surface = 0;
    uint32_t family = 0;
    VkExtent2D extent{};
    VkCommandPool pool{};
    Vexa::X11::QuarterTurn turn;
    std::vector<Image> images;
    vexa_stream stream{}; // only the worker uses it once that runs
    int wake = -1;
    std::thread worker;

    std::mutex mutex; // for the rest and the images' flags
    std::condition_variable changed;
    std::deque<uint32_t> jobs;
    VkResult error = VK_SUCCESS;
    bool retired = false, destroyed = false;

    Swapchain() { stream.fd = -1; }
    Swapchain(const Swapchain &) = delete;
    ~Swapchain() {
        if (worker.joinable()) {
            {
                std::lock_guard lock(mutex);
                destroyed = true;
            }
            eventfd_write(wake, 1);
            worker.join(); // after the GPU is done with every image
        }
        vexa_stream_close(&stream);
        if (wake >= 0) close(wake);
        if (pool) VK(vkDestroyCommandPool)(device, pool, nullptr);
        turn.Destroy();
        for (const Image &i : images) {
            if (i.turned) VK(vkDestroyFence)(device, i.turned, nullptr);
            for (VkImage image : {i.image, i.shownImage}) if (image) VK(vkDestroyImage)(device, image, nullptr);
            for (VkDeviceMemory memory : {i.memory, i.shownMemory}) if (memory) VK(vkFreeMemory)(device, memory, nullptr);
            if (i.shown) AHardwareBuffer_release(i.shown);
        }
    }

    /// Passes finished frames to the app and takes back what Android has released.
    void Work() {
        for (;;) {
            pollfd watched[2]{{wake, POLLIN, 0}, {stream.fd, POLLIN, 0}}; // poll ignores a negative descriptor
            if (poll(watched, 2, -1) < 0 && errno != EINTR) break;
            eventfd_t ignored;
            eventfd_read(wake, &ignored);
            TakeBack();
            for (;;) {
                uint32_t index;
                {
                    std::lock_guard lock(mutex);
                    if (jobs.empty()) {
                        if (destroyed) return;
                        break;
                    }
                    index = jobs.front();
                    jobs.pop_front();
                }
                const VkResult result = VK(vkWaitForFences)(device, 1, &images[index].turned, VK_TRUE, UINT64_MAX);
                const bool sent = result == VK_SUCCESS &&
                    vexa_stream_present(&stream, index, int(extent.width), int(extent.height), VEXA_TURNED | VEXA_OPAQUE);
                if (sent) Vexa_FrameShown();
                else {
                    std::lock_guard lock(mutex);
                    if (result != VK_SUCCESS) error = result;
                }
                TakeBack();
            }
        }
    }

private:
    void TakeBack() {
        vexa_stream_poll(&stream, 0);
        std::lock_guard lock(mutex);
        // Without the app nobody holds anything, and the game goes on unseen.
        for (uint32_t n = 0; n < images.size(); ++n)
            if (images[n].pending && std::find(jobs.begin(), jobs.end(), n) == jobs.end() && (stream.fd < 0 || !stream.buffers[n].shown))
                images[n].pending = false;
        changed.notify_all();
    }
};

std::mutex registry;
std::unordered_map<VkSurfaceKHR, std::unique_ptr<Surface>> surfaces;
std::unordered_map<VkSwapchainKHR, std::shared_ptr<Swapchain>> swapchains;
std::unordered_map<VkDevice, uint32_t> families; // the one with graphics, which frames are turned on

std::optional<uint64_t> Find(VkSurfaceKHR surface) {
    std::lock_guard lock(registry);
    const auto found = surfaces.find(surface);
    return found == surfaces.end() ? std::nullopt : std::optional(found->second->id);
}
std::shared_ptr<Swapchain> Find(VkSwapchainKHR swapchain) {
    std::lock_guard lock(registry);
    const auto found = swapchains.find(swapchain);
    return found == swapchains.end() ? nullptr : found->second;
}

template <class T> T *Chained(const void *next, VkStructureType type) {
    for (auto *entry = static_cast<const VkBaseInStructure *>(next); entry; entry = entry->pNext)
        if (entry->sType == type) return const_cast<T *>(reinterpret_cast<const T *>(entry));
    return nullptr;
}

template <class T, class Write> VkResult Return(const T *all, uint32_t size, uint32_t *count, bool wanted, Write write) {
    if (!wanted) {
        *count = size;
        return VK_SUCCESS;
    }
    *count = std::min(*count, size);
    for (uint32_t n = 0; n < *count; ++n) write(n, all[n]);
    return *count < size ? VK_INCOMPLETE : VK_SUCCESS;
}

std::vector<VkQueueFamilyProperties> Families(VkPhysicalDevice device) {
    uint32_t count = 0;
    VK(vkGetPhysicalDeviceQueueFamilyProperties)(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> all(count);
    VK(vkGetPhysicalDeviceQueueFamilyProperties)(device, &count, all.data());
    return all;
}

// --- surfaces -----------------------------------------------------------------------------------

VkResult CreateSurface(VkInstance, uint64_t id, VkSurfaceKHR *out) {
    auto surface = std::make_unique<Surface>(id);
    *out = reinterpret_cast<VkSurfaceKHR>(surface.get());
    std::lock_guard lock(registry);
    surfaces.emplace(*out, std::move(surface));
    return VK_SUCCESS;
}

void DestroySurface(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator) {
    {
        std::lock_guard lock(registry);
        if (surfaces.erase(surface)) return;
    }
    OTHER(vkDestroySurfaceKHR)(instance, surface, allocator);
}

VkResult Support(VkPhysicalDevice device, uint32_t family, VkSurfaceKHR surface, VkBool32 *out) {
    if (!Find(surface)) return OTHER(vkGetPhysicalDeviceSurfaceSupportKHR)(device, family, surface, out);
    const auto all = Families(device);
    *out = family < all.size() && all[family].queueFlags & VK_QUEUE_GRAPHICS_BIT;
    return VK_SUCCESS;
}

VkResult Capabilities(VkPhysicalDevice device, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR *out) {
    if (!Find(surface)) return OTHER(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)(device, surface, out);
    *out = {};
    out->minImageCount = 2;
    out->maxImageCount = VEXA_WIRE_MAX_BUFFERS;
    out->currentExtent = {UINT32_MAX, UINT32_MAX}; // Wine puts the window's size there
    out->minImageExtent = {1, 1};
    out->maxImageExtent = {8192, 8192};
    out->maxImageArrayLayers = 1;
    out->supportedTransforms = out->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    out->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    out->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                               VK_IMAGE_USAGE_SAMPLED_BIT;
    VkFormatProperties bgra{}, rgba{};
    VK(vkGetPhysicalDeviceFormatProperties)(device, VK_FORMAT_B8G8R8A8_UNORM, &bgra);
    VK(vkGetPhysicalDeviceFormatProperties)(device, VK_FORMAT_R8G8B8A8_UNORM, &rgba);
    if (bgra.optimalTilingFeatures & rgba.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) // for Wine's scaler
        out->supportedUsageFlags |= VK_IMAGE_USAGE_STORAGE_BIT;
    return VK_SUCCESS;
}

VkResult Capabilities2(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR *info, VkSurfaceCapabilities2KHR *out) {
    if (!Find(info->surface)) return OTHER(vkGetPhysicalDeviceSurfaceCapabilities2KHR)(device, info, out);
    // The loader has only FIFO here and makes the other modes itself.
    if (auto *modes = Chained<VkSurfacePresentModeCompatibilityEXT>(out->pNext, VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_EXT)) {
        if (modes->pPresentModes && modes->presentModeCount) modes->pPresentModes[0] = VK_PRESENT_MODE_FIFO_KHR;
        if (!modes->pPresentModes || modes->presentModeCount) modes->presentModeCount = 1;
    }
    if (auto *scaling = Chained<VkSurfacePresentScalingCapabilitiesEXT>(out->pNext, VK_STRUCTURE_TYPE_SURFACE_PRESENT_SCALING_CAPABILITIES_EXT))
        *scaling = {scaling->sType, scaling->pNext, 0, 0, 0, {1, 1}, {8192, 8192}};
    return Capabilities(device, info->surface, &out->surfaceCapabilities);
}

VkResult Formats(VkPhysicalDevice device, VkSurfaceKHR surface, uint32_t *count, VkSurfaceFormatKHR *out) {
    if (!Find(surface)) return OTHER(vkGetPhysicalDeviceSurfaceFormatsKHR)(device, surface, count, out);
    return Return(kFormats, std::size(kFormats), count, out, [&](uint32_t n, const VkSurfaceFormatKHR &format) { out[n] = format; });
}

VkResult Formats2(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR *info, uint32_t *count, VkSurfaceFormat2KHR *out) {
    if (!Find(info->surface)) return OTHER(vkGetPhysicalDeviceSurfaceFormats2KHR)(device, info, count, out);
    return Return(kFormats, std::size(kFormats), count, out, [&](uint32_t n, const VkSurfaceFormatKHR &format) { out[n].surfaceFormat = format; });
}

VkResult Modes(VkPhysicalDevice device, VkSurfaceKHR surface, uint32_t *count, VkPresentModeKHR *out) {
    if (!Find(surface)) return OTHER(vkGetPhysicalDeviceSurfacePresentModesKHR)(device, surface, count, out);
    constexpr VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR};
    return Return(modes, 1, count, out, [&](uint32_t n, VkPresentModeKHR mode) { out[n] = mode; });
}

// --- swapchains ---------------------------------------------------------------------------------

void RegisterDevice(VkPhysicalDevice physical, VkDevice device, const VkDeviceCreateInfo *info) {
    const auto all = Families(physical);
    for (uint32_t n = 0; n < info->queueCreateInfoCount; ++n) {
        const auto &queue = info->pQueueCreateInfos[n];
        if (queue.flags || queue.queueFamilyIndex >= all.size() || !(all[queue.queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
        std::lock_guard lock(registry);
        families.emplace(device, queue.queueFamilyIndex);
    }
    Other<void (*)(VkPhysicalDevice, VkDevice, const VkDeviceCreateInfo *)>("VexaRegisterX11Device")(physical, device, info);
}

void DestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator) {
    {
        std::lock_guard lock(registry);
        families.erase(device);
    }
    OTHER(vkDestroyDevice)(device, allocator);
}

VkResult Bind(VkDevice device, VkImage image, VkDeviceSize size, uint32_t types, const void *next, VkDeviceMemory *memory) {
    if (!types) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next};
    allocate.allocationSize = size;
    allocate.memoryTypeIndex = uint32_t(__builtin_ctz(types));
    const VkResult result = VK(vkAllocateMemory)(device, &allocate, nullptr, memory);
    return result == VK_SUCCESS ? VK(vkBindImageMemory)(device, image, *memory, 0) : result;
}

VkResult CreateGameImage(const Swapchain &s, const VkSwapchainCreateInfoKHR *info, VkImageCreateInfo create, Image &i) {
    const VkFormat plain = WithoutSrgb(info->imageFormat);
    create.format = info->imageFormat;
    create.extent = {s.extent.width, s.extent.height, 1};
    create.usage = info->imageUsage | VK_IMAGE_USAGE_SAMPLED_BIT;
    std::vector<VkFormat> views{plain};
    const auto *listed = Chained<VkImageFormatListCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
    if (listed) views.insert(views.end(), listed->pViewFormats, listed->pViewFormats + listed->viewFormatCount);
    if (plain != info->imageFormat) views.push_back(info->imageFormat);
    VkImageFormatListCreateInfo list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    list.viewFormatCount = uint32_t(views.size());
    list.pViewFormats = views.data();
    const bool mayView = info->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
    if (mayView || plain != info->imageFormat) {
        create.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        if (listed || !mayView) create.pNext = &list; // without a list the game may use any format
    }
    if (const VkResult result = VK(vkCreateImage)(s.device, &create, nullptr, &i.image)) return result;
    VkMemoryRequirements needs{};
    VK(vkGetImageMemoryRequirements)(s.device, i.image, &needs);
    return Bind(s.device, i.image, needs.size, needs.memoryTypeBits, nullptr, &i.memory);
}

VkResult CreateShownImage(const Swapchain &s, VkImageCreateInfo create, Image &i) {
    AHardwareBuffer_Desc wanted{};
    wanted.width = s.extent.height;
    wanted.height = s.extent.width;
    wanted.layers = 1;
    wanted.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM; // any other may crash the phone's interface
    wanted.usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    if (AHardwareBuffer_allocate(&wanted, &i.shown)) {
        i.shown = nullptr;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    const auto properties = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        VK(vkGetDeviceProcAddr)(s.device, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (!properties) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkAndroidHardwareBufferFormatPropertiesANDROID native{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID needs{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    needs.pNext = &native;
    if (const VkResult result = properties(s.device, i.shown, &needs)) return result;
    if (native.format != VK_FORMAT_R8G8B8A8_UNORM) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    const VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
                                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
    create.pNext = &external;
    create.format = VK_FORMAT_R8G8B8A8_UNORM;
    create.extent = {wanted.width, wanted.height, 1};
    create.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (const VkResult result = VK(vkCreateImage)(s.device, &create, nullptr, &i.shownImage)) return result;
    const VkImportAndroidHardwareBufferInfoANDROID from{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, nullptr, i.shown};
    const VkMemoryDedicatedAllocateInfo whole{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &from, i.shownImage, VK_NULL_HANDLE};
    return Bind(s.device, i.shownImage, needs.allocationSize, needs.memoryTypeBits, &whole, &i.shownMemory);
}

VkResult RecordTurn(Swapchain &s, Image &i) {
    VkCommandBufferAllocateInfo one{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    one.commandPool = s.pool;
    one.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    one.commandBufferCount = 1;
    const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (const VkResult result = VK(vkAllocateCommandBuffers)(s.device, &one, &i.turn)) return result;
    if (const VkResult result = VK(vkBeginCommandBuffer)(i.turn, &begin)) return result;
    if (!s.turn.Record(i.turn, i.image, i.shownImage)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // Hands the buffer over. It is not taken back: the next frame does not need what is in it.
    VkImageMemoryBarrier give{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    give.image = i.shownImage;
    give.oldLayout = give.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    give.srcQueueFamilyIndex = s.family;
    give.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
    give.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    give.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK(vkCmdPipelineBarrier)(i.turn, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &give);
    return VK(vkEndCommandBuffer)(i.turn);
}

VkResult Build(Swapchain &s, const VkSwapchainCreateInfoKHR *info) {
    const uint32_t count = std::max(info->minImageCount, kImages);
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = s.family;
    if (const VkResult result = VK(vkCreateCommandPool)(s.device, &pool, nullptr, &s.pool)) return result;
    if (!s.turn.Create(s.device, Load, s.extent.width, s.extent.height, count, WithoutSrgb(info->imageFormat))) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    create.imageType = VK_IMAGE_TYPE_2D;
    create.mipLevels = create.arrayLayers = 1;
    create.samples = VK_SAMPLE_COUNT_1_BIT;
    create.tiling = VK_IMAGE_TILING_OPTIMAL;
    s.images.resize(count);
    for (Image &i : s.images) {
        const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (const VkResult result = VK(vkCreateFence)(s.device, &fence, nullptr, &i.turned)) return result;
        if (const VkResult result = CreateGameImage(s, info, create, i)) return result;
        if (const VkResult result = CreateShownImage(s, create, i)) return result;
        if (const VkResult result = RecordTurn(s, i)) return result;
    }
    // A missing app is no error: the game runs on without a picture.
    vexa_stream_open(&s.stream, std::getenv("VEXA_DRIVER_SOCKET"), VEXA_ROLE_SURFACE, s.surface);
    for (uint32_t n = 0; n < count; ++n)
        vexa_stream_add(&s.stream, n, s.images[n].shown, int(s.extent.width), int(s.extent.height), VEXA_TURNED);
    if (s.stream.fd < 0) Log("[VEXA][DRIVER-WSI] the app does not take the frames\n");
    if ((s.wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) < 0) return VK_ERROR_OUT_OF_HOST_MEMORY;
    try {
        s.worker = std::thread(&Swapchain::Work, &s);
    } catch (const std::system_error &) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    return VK_SUCCESS;
}

VkResult CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    const auto surface = Find(info->surface);
    if (!surface) return OTHER(vkCreateSwapchainKHR)(device, info, allocator, out);
    if (const auto old = Find(info->oldSwapchain)) {
        std::lock_guard lock(old->mutex);
        old->retired = true; // even if this fails
        old->changed.notify_all();
    }
    const bool known = std::any_of(std::begin(kFormats), std::end(kFormats), [&](const auto &format) { return format.format == info->imageFormat; });
    if (!known || info->imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || info->imageArrayLayers != 1 || !info->imageExtent.width ||
        !info->imageExtent.height || info->imageExtent.width > 8192 || info->imageExtent.height > 8192 || info->minImageCount > VEXA_WIRE_MAX_BUFFERS) {
        Log("[VEXA][DRIVER-WSI] refused a swapchain of %ux%u, format %d, %u images\n", info->imageExtent.width, info->imageExtent.height,
            info->imageFormat, info->minImageCount);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const auto s = std::make_shared<Swapchain>();
    {
        std::lock_guard lock(registry);
        const auto family = families.find(device);
        if (family == families.end()) return VK_ERROR_INITIALIZATION_FAILED;
        s->family = family->second;
    }
    s->device = device;
    s->surface = *surface;
    s->extent = info->imageExtent;
    const VkResult result = Build(*s, info);
    Log("[VEXA][DRIVER-WSI] swapchain %ux%u format %d usage 0x%x: %d\n", s->extent.width, s->extent.height, info->imageFormat, info->imageUsage, result);
    if (result != VK_SUCCESS) return result;
    *out = reinterpret_cast<VkSwapchainKHR>(s.get());
    std::lock_guard lock(registry);
    swapchains.emplace(*out, s);
    return VK_SUCCESS;
}

void DestroySwapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *allocator) {
    std::shared_ptr<Swapchain> last;
    {
        std::lock_guard lock(registry);
        if (const auto found = swapchains.find(swapchain); found != swapchains.end()) {
            last = std::move(found->second);
            swapchains.erase(found);
        }
    }
    if (!last) OTHER(vkDestroySwapchainKHR)(device, swapchain, allocator);
}

VkResult Images(VkDevice device, VkSwapchainKHR swapchain, uint32_t *count, VkImage *out) {
    const auto s = Find(swapchain);
    if (!s) return OTHER(vkGetSwapchainImagesKHR)(device, swapchain, count, out);
    return Return(s->images.data(), uint32_t(s->images.size()), count, out, [&](uint32_t n, const Image &i) { out[n] = i.image; });
}

VkResult Acquire(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t *out) {
    const auto s = Find(swapchain);
    if (!s) return OTHER(vkAcquireNextImageKHR)(device, swapchain, timeout, semaphore, fence, out);
    uint32_t index = 0;
    {
        std::unique_lock lock(s->mutex);
        const auto ready = [&] {
            if (s->retired || s->error != VK_SUCCESS) return true;
            for (index = 0; index < s->images.size(); ++index)
                if (!s->images[index].acquired && !s->images[index].pending) return true;
            return false;
        };
        // An hour stands for forever: the clock would overflow.
        if (!s->changed.wait_for(lock, std::chrono::nanoseconds(std::min<uint64_t>(timeout, 3600'000'000'000)), ready))
            return timeout ? VK_TIMEOUT : VK_NOT_READY;
        if (s->error != VK_SUCCESS) return s->error;
        if (s->retired) return VK_ERROR_OUT_OF_DATE_KHR;
        s->images[index].acquired = true;
    }
    // Nobody reads the image any more, so there is nothing to wait for on the GPU.
    VkQueue queue{};
    VK(vkGetDeviceQueue)(device, s->family, 0, &queue);
    VkSubmitInfo signal{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    signal.signalSemaphoreCount = semaphore ? 1 : 0;
    signal.pSignalSemaphores = &semaphore;
    const VkResult result = OTHER(vkQueueSubmit)(queue, 1, &signal, fence);
    if (result != VK_SUCCESS) {
        std::lock_guard lock(s->mutex);
        s->images[index].acquired = false;
        return result;
    }
    *out = index;
    return VK_SUCCESS;
}

VkResult Acquire2(VkDevice device, const VkAcquireNextImageInfoKHR *info, uint32_t *out) {
    if (!Find(info->swapchain)) return OTHER(vkAcquireNextImage2KHR)(device, info, out);
    return Acquire(device, info->swapchain, info->timeout, info->semaphore, info->fence, out);
}

VkResult PresentOne(VkQueue queue, Swapchain &s, uint32_t index, VkSubmitInfo submit) {
    std::lock_guard lock(s.mutex);
    if (s.error != VK_SUCCESS) return s.error;
    if (index >= s.images.size() || !s.images[index].acquired) return VK_ERROR_OUT_OF_DATE_KHR;
    Image &i = s.images[index];
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &i.turn;
    VkResult result = VK(vkResetFences)(s.device, 1, &i.turned);
    if (result == VK_SUCCESS) result = OTHER(vkQueueSubmit)(queue, 1, &submit, i.turned);
    if (result != VK_SUCCESS) return s.error = result;
    i.acquired = false;
    i.pending = true;
    s.jobs.push_back(index);
    eventfd_write(s.wake, 1);
    return VK_SUCCESS;
}

VkResult Present(VkQueue queue, const VkPresentInfoKHR *info) {
    std::vector<std::shared_ptr<Swapchain>> all(info->swapchainCount);
    bool any = false;
    for (uint32_t n = 0; n < info->swapchainCount; ++n) any |= bool(all[n] = Find(info->pSwapchains[n]));
    if (!any) return OTHER(vkQueuePresentKHR)(queue, info); // a process has one display driver, so they don't mix

    const std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = info->waitSemaphoreCount;
    submit.pWaitSemaphores = info->pWaitSemaphores;
    submit.pWaitDstStageMask = stages.data();
    VkResult merged = VK_SUCCESS;
    for (uint32_t n = 0; n < info->swapchainCount; ++n) {
        const VkResult result = all[n] ? PresentOne(queue, *all[n], info->pImageIndices[n], submit) : VK_ERROR_OUT_OF_DATE_KHR;
        if (result == VK_SUCCESS) submit.waitSemaphoreCount = 0; // the first one waits for all: later ones on the queue come after it
        if (info->pResults) info->pResults[n] = result;
        merged = Vexa::X11::MergePresentResult(merged, result);
    }
    // The semaphores are waited for and the fences signaled whatever became of the frames.
    if (submit.waitSemaphoreCount && merged != VK_ERROR_DEVICE_LOST) OTHER(vkQueueSubmit)(queue, 1, &submit, VK_NULL_HANDLE);
    const auto *fences = Chained<VkSwapchainPresentFenceInfoEXT>(info->pNext, VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT);
    for (uint32_t n = 0; fences && merged != VK_ERROR_DEVICE_LOST && n < fences->swapchainCount; ++n)
        if (fences->pFences[n]) OTHER(vkQueueSubmit)(queue, 0, nullptr, fences->pFences[n]);
    return merged;
}

VkResult ReleaseImages(VkDevice, const VkReleaseSwapchainImagesInfoEXT *info) {
    const auto s = Find(info->swapchain);
    if (!s) return VK_ERROR_SURFACE_LOST_KHR; // the X11 side has no such function
    std::lock_guard lock(s->mutex);
    for (uint32_t n = 0; n < info->imageIndexCount; ++n)
        if (info->pImageIndices[n] < s->images.size()) s->images[info->pImageIndices[n]].acquired = false;
    s->changed.notify_all();
    return VK_SUCCESS;
}
} // namespace

void *Vexa_DriverVulkanGetProcAddr(const char *name) {
    static const std::pair<const char *, void *> entries[] = {
#define ENTRY(name, function) {name, reinterpret_cast<void *>(function)}
        ENTRY("VexaCreateDriverSurface", CreateSurface),
        ENTRY("VexaRegisterX11Device", RegisterDevice),
        ENTRY("vkDestroyDevice", DestroyDevice),
        ENTRY("vkDestroySurfaceKHR", DestroySurface),
        ENTRY("vkGetPhysicalDeviceSurfaceSupportKHR", Support),
        ENTRY("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", Capabilities),
        ENTRY("vkGetPhysicalDeviceSurfaceCapabilities2KHR", Capabilities2),
        ENTRY("vkGetPhysicalDeviceSurfaceFormatsKHR", Formats),
        ENTRY("vkGetPhysicalDeviceSurfaceFormats2KHR", Formats2),
        ENTRY("vkGetPhysicalDeviceSurfacePresentModesKHR", Modes),
        ENTRY("vkCreateSwapchainKHR", CreateSwapchain),
        ENTRY("vkDestroySwapchainKHR", DestroySwapchain),
        ENTRY("vkGetSwapchainImagesKHR", Images),
        ENTRY("vkAcquireNextImageKHR", Acquire),
        ENTRY("vkAcquireNextImage2KHR", Acquire2),
        ENTRY("vkQueuePresentKHR", Present),
        ENTRY("vkReleaseSwapchainImagesEXT", ReleaseImages),
#undef ENTRY
    };
    for (const auto &[entry, function] : entries)
        if (!std::strcmp(entry, name)) return function;
    return Vexa_X11VulkanGetProcAddr(name);
}
