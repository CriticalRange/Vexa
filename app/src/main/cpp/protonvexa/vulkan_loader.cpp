// libvulkan.so.1 of Proton VEXA.
//
// Wine opens this library by name and asks it for every Vulkan function. Almost all calls go on to
// Android's loader and the phone's driver; this file changes what differs between a Linux desktop
// and this driver, and sends window surfaces and swapchains to VEXA's X11 presentation
// (x11/vulkan_wsi.cpp). That shares each image with the X server as an AHardwareBuffer, so it gets
// to the screen without being copied between processes, and a new Android Surface (rotation,
// background) concerns only the X server: a game's swapchain stays valid.
//
// The x86 runtime does the same work in FEX/ThunkLibs/libvulkan/Host.cpp, inside the emulator.
#define VK_USE_PLATFORM_ANDROID_KHR
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <linux/dma-buf.h>
#include <mutex>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>

#include "../x11/vulkan_wsi.h"
#include "../x11/performance_hints.h"
#include "spirv_fixes.h"
#include "spirv_geometry.h"
#include "view_handles.h"

// Xlib and xcb are not in the NDK. Only these two layouts are needed of them.
struct VkXlibSurfaceCreateInfoKHR {
    VkStructureType sType;
    const void *pNext;
    VkFlags flags;
    void *dpy;
    unsigned long window;
};
struct VkXcbSurfaceCreateInfoKHR {
    VkStructureType sType;
    const void *pNext;
    VkFlags flags;
    void *connection;
    uint32_t window;
};

namespace {

bool Flag(const char *name) {
    const char *value = std::getenv(name);
    return value && !std::strcmp(value, "1");
}

__attribute__((format(printf, 1, 2))) void Log(const char *format, ...) {
    va_list values;
    va_start(values, format);
    std::vfprintf(stderr, format, values);
    va_end(values);
    std::fflush(stderr);
}

// Android finds layers only in an app's own library directory, which a program started outside the
// Java runtime has to name itself. The loader looks once, at the first call it gets, so this comes
// before every other call.
void SetLayerPath() {
    static std::once_flag once;
    std::call_once(once, [] {
        const char *path = std::getenv("VEXA_VULKAN_LAYER_PATH");
        if (!path) path = std::getenv("VEXA_SHADER_LAYER_PATH");
        if (!path) return;
        void *library = dlopen("libgraphicsenv.so", RTLD_NOW | RTLD_LOCAL);
        if (!library) return;
        const auto get = reinterpret_cast<void *(*)()>(dlsym(library, "_ZN7android11GraphicsEnv11getInstanceEv"));
        const auto set = reinterpret_cast<void (*)(void *, void *, const std::string &)>(dlsym(library,
            "_ZN7android11GraphicsEnv13setLayerPathsEPNS_21NativeLoaderNamespaceERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE"));
        if (get && set) set(get(), nullptr, std::string(path));
        else Log("[VEXA][SHADER] Android layer-path API unavailable\n");
    });
}

void *Library() {
    static void *library = [] {
        SetLayerPath();
        // The full path: our own file carries the same name.
        void *handle = dlopen("/system/lib64/libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!handle) Log("[VEXA][VK] cannot open Android's Vulkan loader: %s\n", dlerror());
        return handle;
    }();
    return library;
}

template <class T> T Exported(const char *name) {
    return Library() ? reinterpret_cast<T>(dlsym(Library(), name)) : nullptr;
}
#define REAL(name) Exported<PFN_##name>(#name)

template <class T> T Wsi(const char *name) {
    return reinterpret_cast<T>(Vexa_X11VulkanGetProcAddr(name));
}

// --- device table -------------------------------------------------------------------------------

#define DEVICE_FUNCTIONS(X) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateGraphicsPipelines) X(vkCreateComputePipelines) \
    X(vkGetImageMemoryRequirements2) X(vkGetBufferMemoryRequirements2) X(vkGetDeviceImageMemoryRequirements) \
    X(vkGetDeviceBufferMemoryRequirements) X(vkCmdPipelineBarrier) X(vkCmdPipelineBarrier2) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkCreateBuffer) X(vkMapMemory) X(vkUnmapMemory) \
    X(vkFlushMappedMemoryRanges) X(vkInvalidateMappedMemoryRanges) \
    X(vkCreateImageView) X(vkDestroyImageView)

struct Device {
#define MEMBER(name) PFN_##name name{};
    DEVICE_FUNCTIONS(MEMBER)
#undef MEMBER
    VkPhysicalDeviceMemoryProperties memory{};
    bool placedMaps = false;
    bool mali = false;
};

std::mutex deviceMutex;
std::unordered_map<VkDevice, Device *> devices;
// Nearly every process has one device; finding it must not cost a lock in each command.
std::atomic<Device *> onlyDevice{nullptr};
std::atomic<uint32_t> deviceCount{0};

Device *Find(VkDevice handle) {
    if (deviceCount.load(std::memory_order_acquire) == 1)
        if (Device *device = onlyDevice.load(std::memory_order_acquire)) return device;
    std::lock_guard lock(deviceMutex);
    const auto found = devices.find(handle);
    return found == devices.end() ? nullptr : found->second;
}

// --- instance -----------------------------------------------------------------------------------

constexpr const char *kXlibSurface = "VK_KHR_xlib_surface";
constexpr const char *kXcbSurface = "VK_KHR_xcb_surface";
constexpr const char *kHeadlessSurface = "VK_EXT_headless_surface";
// What Wine expects of a desktop driver and this library provides itself.
constexpr std::array<std::pair<const char *, uint32_t>, 3> kOwnInstanceExtensions{{
    {kXlibSurface, 6}, {kXcbSurface, 6}, {kHeadlessSurface, 1}}};

bool IsOwnInstanceExtension(const char *name) {
    return std::any_of(kOwnInstanceExtensions.begin(), kOwnInstanceExtensions.end(),
                       [&](const auto &entry) { return !std::strcmp(entry.first, name); });
}

// Presentation extensions that belong to Android's swapchains. Ours do not implement them, so a
// program must not find them.
constexpr const char *kHiddenDeviceExtensions[] = {
    "VK_KHR_present_id", "VK_KHR_present_wait", "VK_KHR_present_id2", "VK_KHR_present_wait2",
    "VK_KHR_incremental_present", "VK_KHR_shared_presentable_image", "VK_GOOGLE_display_timing",
    "VK_EXT_hdr_metadata", "VK_EXT_present_timing", "VK_KHR_display_swapchain",
    "VK_EXT_full_screen_exclusive", "VK_EXT_image_compression_control_swapchain"};

bool IsHiddenDeviceExtension(const char *name) {
    return std::any_of(std::begin(kHiddenDeviceExtensions), std::end(kHiddenDeviceExtensions),
                       [&](const char *hidden) { return !std::strcmp(hidden, name); });
}

template <class T> VkResult Return(const std::vector<T> &all, uint32_t *count, T *out) {
    if (!out) {
        *count = static_cast<uint32_t>(all.size());
        return VK_SUCCESS;
    }
    const uint32_t written = std::min<uint32_t>(*count, all.size());
    std::copy_n(all.begin(), written, out);
    *count = written;
    return written < all.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateInstanceExtensions(const char *layer, uint32_t *count, VkExtensionProperties *out) {
    const auto real = REAL(vkEnumerateInstanceExtensionProperties);
    if (!real) return VK_ERROR_INITIALIZATION_FAILED;
    if (layer && *layer) return real(layer, count, out);
    uint32_t available = 0;
    VkResult result = real(nullptr, &available, nullptr);
    if (result != VK_SUCCESS) return result;
    std::vector<VkExtensionProperties> all(available);
    result = real(nullptr, &available, all.data());
    if (result < 0) return result;
    all.resize(available);
    for (const auto &[name, version] : kOwnInstanceExtensions) {
        VkExtensionProperties extension{};
        std::snprintf(extension.extensionName, sizeof extension.extensionName, "%s", name);
        extension.specVersion = version;
        all.push_back(extension);
    }
    return Return(all, count, out);
}

struct OptionalLayer {
    const char *name, *directoryVariable, *tag;
};
// Fossilize stays above BCn so that it records the game's pipelines, not the texture encoder's.
constexpr OptionalLayer kOptionalLayers[] = {{"VK_LAYER_fossilize", "VEXA_SHADER_CACHE_DIR", "SHADER"},
                                             {"VK_LAYER_VEXA_bcn", "VEXA_BCN_CACHE_DIR", "TEXTURE"}};

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator, VkInstance *out) {
    const auto real = REAL(vkCreateInstance);
    if (!real) return VK_ERROR_INITIALIZATION_FAILED;
    VkInstanceCreateInfo patched = *info;
    std::vector<const char *> extensions;
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i)
        if (!IsOwnInstanceExtension(info->ppEnabledExtensionNames[i])) extensions.push_back(info->ppEnabledExtensionNames[i]);
    const auto add = [](std::vector<const char *> &list, const char *name) {
        if (std::none_of(list.begin(), list.end(), [&](const char *entry) { return !std::strcmp(entry, name); })) list.push_back(name);
    };
    add(extensions, "VK_KHR_external_memory_capabilities");
    add(extensions, "VK_KHR_get_physical_device_properties2");
    patched.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    patched.ppEnabledExtensionNames = extensions.data();
    patched.flags &= ~static_cast<VkInstanceCreateFlags>(VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR);

    std::vector<const char *> layers(info->ppEnabledLayerNames, info->ppEnabledLayerNames + info->enabledLayerCount);
    std::vector<VkLayerProperties> available;
    if (const auto enumerate = REAL(vkEnumerateInstanceLayerProperties)) {
        uint32_t count = 0;
        if (enumerate(&count, nullptr) == VK_SUCCESS) {
            available.resize(count);
            if (enumerate(&count, available.data()) < 0) count = 0;
            available.resize(count);
        }
    }
    for (const auto &layer : kOptionalLayers) {
        const char *directory = std::getenv(layer.directoryVariable);
        if (!directory || !*directory) continue;
        if (std::none_of(available.begin(), available.end(), [&](const auto &entry) { return !std::strcmp(entry.layerName, layer.name); })) {
            Log("[VEXA][%s] %s layer unavailable\n", layer.tag, layer.name);
            continue;
        }
        add(layers, layer.name);
        Log("[VEXA][%s] %s requested\n", layer.tag, layer.name);
    }
    patched.enabledLayerCount = static_cast<uint32_t>(layers.size());
    patched.ppEnabledLayerNames = layers.data();

    const VkResult result = real(&patched, allocator, out);
    if (result != VK_SUCCESS) {
        Log("[VEXA][VK] vkCreateInstance failed: %d\n", result);
        return result;
    }
    for (const auto &layer : kOptionalLayers) {
        const char *directory = std::getenv(layer.directoryVariable);
        if (!directory || std::none_of(layers.begin(), layers.end(), [&](const char *name) { return !std::strcmp(name, layer.name); })) continue;
        if (FILE *file = std::fopen((std::string(directory) + "/layer-enabled.txt").c_str(), "w")) {
            std::fprintf(file, "%s\n", layer.name);
            std::fclose(file);
        }
    }
    return result;
}

// --- surfaces -----------------------------------------------------------------------------------

VkResult CreateWindowSurface(VkInstance instance, uint32_t window, VkSurfaceKHR *out) {
    using Create = VkResult (*)(VkInstance, uint32_t, VkSurfaceKHR *);
    return Wsi<Create>("VexaCreateX11Surface")(instance, window, out);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateXlibSurface(VkInstance instance, const VkXlibSurfaceCreateInfoKHR *info, const VkAllocationCallbacks *, VkSurfaceKHR *out) {
    return CreateWindowSurface(instance, static_cast<uint32_t>(info->window), out);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateXcbSurface(VkInstance instance, const VkXcbSurfaceCreateInfoKHR *info, const VkAllocationCallbacks *, VkSurfaceKHR *out) {
    return CreateWindowSurface(instance, info->window, out);
}

// Offered so that Wine accepts the driver without a display; nothing can be shown on it.
VKAPI_ATTR VkResult VKAPI_CALL CreateHeadlessSurface(VkInstance, const void *, const VkAllocationCallbacks *, VkSurfaceKHR *) {
    return VK_ERROR_INITIALIZATION_FAILED;
}

VkBool32 CanPresent(VkPhysicalDevice device, uint32_t family) {
    uint32_t count = 0;
    REAL(vkGetPhysicalDeviceQueueFamilyProperties)(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    REAL(vkGetPhysicalDeviceQueueFamilyProperties)(device, &count, families.data());
    return family < count && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT);
}
VKAPI_ATTR VkBool32 VKAPI_CALL XlibPresentation(VkPhysicalDevice device, uint32_t family, void *, unsigned long) { return CanPresent(device, family); }
VKAPI_ATTR VkBool32 VKAPI_CALL XcbPresentation(VkPhysicalDevice device, uint32_t family, void *, uint32_t) { return CanPresent(device, family); }

// --- physical device ----------------------------------------------------------------------------

// A 32-bit Windows program needs its buffers below 4 GB. Wine asks for that with
// VK_EXT_map_memory_placed, which Mali does not have; PlacedMemory below provides it.
bool HasExtension(VkPhysicalDevice device, const char *name) {
    uint32_t count = 0;
    const auto real = REAL(vkEnumerateDeviceExtensionProperties);
    if (!real || real(device, nullptr, &count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> all(count);
    if (real(device, nullptr, &count, all.data()) < 0) return false;
    return std::any_of(all.begin(), all.begin() + count, [&](const auto &entry) { return !std::strcmp(entry.extensionName, name); });
}

bool ProvidePlacedMaps(VkPhysicalDevice device) {
    static std::mutex mutex;
    static std::unordered_map<VkPhysicalDevice, bool> known;
    std::lock_guard lock(mutex);
    const auto [entry, added] = known.try_emplace(device, false);
    if (added)
        entry->second = !Flag("VEXA_VK_NO_PLACED_MAPS") && !HasExtension(device, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME) &&
                        HasExtension(device, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME) &&
                        HasExtension(device, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
    return entry->second;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensions(VkPhysicalDevice device, const char *layer, uint32_t *count, VkExtensionProperties *out) {
    const auto real = REAL(vkEnumerateDeviceExtensionProperties);
    if (layer && *layer) return real(device, layer, count, out);
    uint32_t available = 0;
    VkResult result = real(device, nullptr, &available, nullptr);
    if (result != VK_SUCCESS) return result;
    std::vector<VkExtensionProperties> all(available);
    result = real(device, nullptr, &available, all.data());
    if (result < 0) return result;
    all.resize(available);
    std::erase_if(all, [](const auto &entry) { return IsHiddenDeviceExtension(entry.extensionName); });
    if (ProvidePlacedMaps(device)) {
        for (const auto &[name, version] : {std::pair{VK_KHR_MAP_MEMORY_2_EXTENSION_NAME, VK_KHR_MAP_MEMORY_2_SPEC_VERSION},
                                            std::pair{VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME, VK_EXT_MAP_MEMORY_PLACED_SPEC_VERSION}}) {
            if (std::any_of(all.begin(), all.end(), [&](const auto &entry) { return !std::strcmp(entry.extensionName, name); })) continue;
            VkExtensionProperties extension{};
            std::snprintf(extension.extensionName, sizeof extension.extensionName, "%s", name);
            extension.specVersion = static_cast<uint32_t>(version);
            all.push_back(extension);
        }
    }
    return Return(all, count, out);
}

VKAPI_ATTR void VKAPI_CALL GetFeatures2(VkPhysicalDevice device, VkPhysicalDeviceFeatures2 *out) {
    REAL(vkGetPhysicalDeviceFeatures2)(device, out);
    for (auto *node = static_cast<VkBaseOutStructure *>(out->pNext); node; node = node->pNext) {
        switch (static_cast<int>(node->sType)) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR:
            reinterpret_cast<VkPhysicalDevicePresentIdFeaturesKHR *>(node)->presentId = VK_FALSE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR:
            reinterpret_cast<VkPhysicalDevicePresentWaitFeaturesKHR *>(node)->presentWait = VK_FALSE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT:
            if (ProvidePlacedMaps(device)) {
                auto *features = reinterpret_cast<VkPhysicalDeviceMapMemoryPlacedFeaturesEXT *>(node);
                features->memoryMapPlaced = VK_TRUE;
                features->memoryMapRangePlaced = VK_FALSE;
                features->memoryUnmapReserve = VK_TRUE;
            }
            break;
        default: break;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL GetProperties2(VkPhysicalDevice device, VkPhysicalDeviceProperties2 *out) {
    REAL(vkGetPhysicalDeviceProperties2)(device, out);
    for (auto *node = static_cast<VkBaseOutStructure *>(out->pNext); node; node = node->pNext)
        if (static_cast<int>(node->sType) == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT && ProvidePlacedMaps(device))
            reinterpret_cast<VkPhysicalDeviceMapMemoryPlacedPropertiesEXT *>(node)->minPlacedMemoryMapAlignment = 0x10000;
}

// --- device -------------------------------------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *allocator, VkDevice *out) {
    VkDeviceCreateInfo patched = *info;
    std::vector<const char *> extensions(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
    const auto add = [&](const char *name) {
        if (std::none_of(extensions.begin(), extensions.end(), [&](const char *entry) { return !std::strcmp(entry, name); })) extensions.push_back(name);
    };
    bool placed = false;
    if (ProvidePlacedMaps(physical)) {
        const auto asked = [](const char *name) { return !std::strcmp(name, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME); };
        placed = std::any_of(extensions.begin(), extensions.end(), asked);
        std::erase_if(extensions, asked);
        if (!HasExtension(physical, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME))
            std::erase_if(extensions, [](const char *name) { return !std::strcmp(name, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME); });
        if (placed) {
            add(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
            add(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME);
        }
    }
    for (const char *name : {"VK_ANDROID_external_memory_android_hardware_buffer", "VK_EXT_queue_family_foreign",
                             "VK_KHR_external_memory", "VK_KHR_dedicated_allocation", "VK_KHR_get_memory_requirements2"}) add(name);
    patched.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    patched.ppEnabledExtensionNames = extensions.data();

    // The driver does not know the feature structure of an extension it lacks; take it out of the
    // chain for the call and put it back, so the caller's structures end up unchanged.
    VkBaseInStructure *before = nullptr;
    const VkBaseInStructure *removed = nullptr;
    if (placed) {
        for (auto *node = reinterpret_cast<VkBaseInStructure *>(&patched); node->pNext; node = const_cast<VkBaseInStructure *>(node->pNext)) {
            if (static_cast<int>(node->pNext->sType) != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT) continue;
            before = node;
            removed = node->pNext;
            node->pNext = removed->pNext;
            break;
        }
    }
    const VkResult result = REAL(vkCreateDevice)(physical, &patched, allocator, out);
    if (removed) before->pNext = removed;
    if (result != VK_SUCCESS) {
        Log("[VEXA][VK] vkCreateDevice failed: %d\n", result);
        return result;
    }
    using Register = void (*)(VkPhysicalDevice, VkDevice, const VkDeviceCreateInfo *);
    Wsi<Register>("VexaRegisterX11Device")(physical, *out, &patched);

    auto *device = new Device;
    const auto get = REAL(vkGetDeviceProcAddr);
#define LOAD(name) \
    device->name = reinterpret_cast<PFN_##name>(get(*out, #name)); \
    if (!device->name) device->name = reinterpret_cast<PFN_##name>(get(*out, #name "KHR"));
    DEVICE_FUNCTIONS(LOAD)
#undef LOAD
    REAL(vkGetPhysicalDeviceMemoryProperties)(physical, &device->memory);
    device->placedMaps = placed;
    VkPhysicalDeviceProperties properties;
    REAL(vkGetPhysicalDeviceProperties)(physical, &properties);
    device->mali = properties.vendorID == 0x13b5 && !Flag("VEXA_VK_NO_MALI_FIXES");
    std::lock_guard lock(deviceMutex);
    devices[*out] = device;
    onlyDevice.store(device, std::memory_order_release);
    deviceCount.store(static_cast<uint32_t>(devices.size()), std::memory_order_release);
    if (placed) Log("[VEXA][VK] 32-bit program: buffers are mapped at Wine's addresses\n");
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice handle, const VkAllocationCallbacks *allocator) {
    if (!handle) return;
    Wsi<PFN_vkDestroyDevice>("vkDestroyDevice")(handle, allocator);
    std::lock_guard lock(deviceMutex);
    const auto found = devices.find(handle);
    if (found == devices.end()) return;
    delete found->second;
    devices.erase(found);
    onlyDevice.store(devices.empty() ? nullptr : devices.begin()->second, std::memory_order_release);
    deviceCount.store(static_cast<uint32_t>(devices.size()), std::memory_order_release);
}

// --- shaders and pipelines ----------------------------------------------------------------------

VkResult CreateModule(Device &device, VkDevice handle, const VkShaderModuleCreateInfo *info, const VkAllocationCallbacks *allocator, VkShaderModule *out) {
    // Mali folds specialization constants inside a plain OpConstantComposite to their defaults.
    static const bool keep = Flag("VEXA_VK_NO_SPEC_COMPOSITE_FIX");
    std::vector<uint32_t> words;
    VkShaderModuleCreateInfo patched = *info;
    if (!keep && VexaFixSpecConstantComposites(info->pCode, info->codeSize / 4, words)) {
        patched.pCode = words.data();
        if (device.vkCreateShaderModule(handle, &patched, allocator, out) == VK_SUCCESS) return VK_SUCCESS;
    }
    if (std::vector<uint32_t> blocks; device.mali && vexa::FixGeometryPosition(patched.pCode, patched.codeSize / 4, blocks)) {
        patched.pCode = blocks.data();
        patched.codeSize = blocks.size() * 4;
        if (device.vkCreateShaderModule(handle, &patched, allocator, out) == VK_SUCCESS) return VK_SUCCESS;
    }
    return device.vkCreateShaderModule(handle, info, allocator, out);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice handle, const VkShaderModuleCreateInfo *info, const VkAllocationCallbacks *allocator, VkShaderModule *out) {
    return CreateModule(*Find(handle), handle, info, allocator, out);
}

// DXVK chains the shader's code to a pipeline stage without a module (maintenance5). Mali reads the
// missing module, so such stages get a real one for the duration of the call.
const VkShaderModuleCreateInfo *InlineCode(const VkPipelineShaderStageCreateInfo &stage) {
    if (stage.module != VK_NULL_HANDLE) return nullptr;
    for (auto *node = static_cast<const VkBaseInStructure *>(stage.pNext); node; node = node->pNext)
        if (node->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) return reinterpret_cast<const VkShaderModuleCreateInfo *>(node);
    return nullptr;
}

struct StageModules {
    Device &device;
    VkDevice handle;
    std::vector<VkShaderModule> modules;
    ~StageModules() {
        for (const auto module : modules) device.vkDestroyShaderModule(handle, module, nullptr);
    }
    VkResult Fill(VkPipelineShaderStageCreateInfo &stage) {
        const auto *code = InlineCode(stage);
        if (!code) return VK_SUCCESS;
        VkShaderModule module = VK_NULL_HANDLE;
        const VkResult result = CreateModule(device, handle, code, nullptr, &module);
        if (result != VK_SUCCESS) return result;
        modules.push_back(module);
        stage.module = module;
        return VK_SUCCESS;
    }
};

// Mali crashes on dual-source factors left behind in a disabled blend state, if the write mask is partial
// and the format one it cannot blend. Returns the state if it has such factors and the pipeline uses it.
const VkPipelineColorBlendStateCreateInfo *UnusedDualSource(const VkGraphicsPipelineCreateInfo &info) {
    const auto *blend = info.pColorBlendState;
    if (!blend) return nullptr;
    // Programs may leave a dangling pointer where the state has no meaning.
    for (auto *node = static_cast<const VkBaseInStructure *>(info.pNext); node; node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT &&
            !(reinterpret_cast<const VkGraphicsPipelineLibraryCreateInfoEXT *>(node)->flags & VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT)) return nullptr;
        if (node->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO && !info.renderPass &&
            !reinterpret_cast<const VkPipelineRenderingCreateInfo *>(node)->colorAttachmentCount) return nullptr;
    }
    bool discardKnown = true;
    if (info.pDynamicState)
        for (uint32_t i = 0; i < info.pDynamicState->dynamicStateCount; ++i) {
            const auto state = info.pDynamicState->pDynamicStates[i];
            if (state == VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT || state == VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT) return nullptr;
            if (state == VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE) discardKnown = false;
        }
    if (discardKnown && info.stageCount && info.pRasterizationState && info.pRasterizationState->rasterizerDiscardEnable) return nullptr;
    if (!blend->pAttachments) return nullptr;
    const auto dual = [](VkBlendFactor factor) { return factor >= VK_BLEND_FACTOR_SRC1_COLOR && factor <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA; };
    const bool found = std::any_of(blend->pAttachments, blend->pAttachments + blend->attachmentCount, [&](const auto &state) {
        return !state.blendEnable && (dual(state.srcColorBlendFactor) || dual(state.dstColorBlendFactor) || dual(state.srcAlphaBlendFactor) || dual(state.dstAlphaBlendFactor));
    });
    return found ? blend : nullptr;
}

struct BlendCopy {
    VkPipelineColorBlendStateCreateInfo state;
    std::vector<VkPipelineColorBlendAttachmentState> attachments;
};

VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice handle, VkPipelineCache cache, uint32_t count, const VkGraphicsPipelineCreateInfo *info, const VkAllocationCallbacks *allocator, VkPipeline *out) {
    Device &device = *Find(handle);
    StageModules modules{device, handle, {}};
    std::vector<VkGraphicsPipelineCreateInfo> patched;
    std::vector<std::vector<VkPipelineShaderStageCreateInfo>> stages;
    std::vector<BlendCopy> blends;
    for (uint32_t i = 0; i < count; ++i) {
        const auto *blend = device.mali ? UnusedDualSource(info[i]) : nullptr;
        const bool inlined = std::any_of(info[i].pStages, info[i].pStages + info[i].stageCount, [](const auto &stage) { return InlineCode(stage) != nullptr; });
        if (!blend && !inlined) continue;
        if (patched.empty()) {
            patched.assign(info, info + count);
            stages.resize(count);
            blends.resize(count);
        }
        if (blend) {
            auto &copy = blends[i];
            copy.state = *blend;
            copy.attachments.assign(blend->pAttachments, blend->pAttachments + blend->attachmentCount);
            for (auto &state : copy.attachments)
                if (!state.blendEnable) state = {VK_FALSE, {}, {}, {}, {}, {}, {}, state.colorWriteMask};
            copy.state.pAttachments = copy.attachments.data();
            patched[i].pColorBlendState = &copy.state;
        }
        if (!inlined) continue;
        stages[i].assign(info[i].pStages, info[i].pStages + info[i].stageCount);
        patched[i].pStages = stages[i].data();
        for (auto &stage : stages[i])
            if (const VkResult result = modules.Fill(stage); result != VK_SUCCESS) {
                std::fill_n(out, count, VkPipeline{});
                return result;
            }
    }
    return device.vkCreateGraphicsPipelines(handle, cache, count, patched.empty() ? info : patched.data(), allocator, out);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice handle, VkPipelineCache cache, uint32_t count, const VkComputePipelineCreateInfo *info, const VkAllocationCallbacks *allocator, VkPipeline *out) {
    Device &device = *Find(handle);
    StageModules modules{device, handle, {}};
    std::vector<VkComputePipelineCreateInfo> patched;
    for (uint32_t i = 0; i < count; ++i) {
        if (!InlineCode(info[i].stage)) continue;
        if (patched.empty()) patched.assign(info, info + count);
        if (const VkResult result = modules.Fill(patched[i].stage); result != VK_SUCCESS) {
            std::fill_n(out, count, VkPipeline{});
            return result;
        }
    }
    return device.vkCreateComputePipelines(handle, cache, count, patched.empty() ? info : patched.data(), allocator, out);
}

// --- image views --------------------------------------------------------------------------------

vexa::ViewHandles &Views() {
    static auto *views = new vexa::ViewHandles; // the driver may free views while the process ends
    return *views;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice handle, const VkImageViewCreateInfo *info, const VkAllocationCallbacks *allocator, VkImageView *out) {
    Device &device = *Find(handle);
    return device.vkCreateImageView(handle, info, device.mali ? Views().For(info->format) : allocator, out);
}

VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice handle, VkImageView view, const VkAllocationCallbacks *allocator) {
    Device &device = *Find(handle);
    device.vkDestroyImageView(handle, view, device.mali ? Views().Any() : allocator);
}

// --- memory -------------------------------------------------------------------------------------

// Mali prefers a memory object of its own for most images, which costs one kernel allocation per
// texture. Only what it requires stays.
void ClearDedicatedPreference(VkMemoryRequirements2 *requirements) {
    static const bool keep = Flag("VEXA_VK_KEEP_DEDICATED_PREF");
    if (keep) return;
    for (auto *node = static_cast<VkBaseOutStructure *>(requirements->pNext); node; node = node->pNext) {
        if (node->sType != VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS) continue;
        auto *dedicated = reinterpret_cast<VkMemoryDedicatedRequirements *>(node);
        if (!dedicated->requiresDedicatedAllocation) dedicated->prefersDedicatedAllocation = VK_FALSE;
    }
}

VKAPI_ATTR void VKAPI_CALL GetImageRequirements(VkDevice handle, const VkImageMemoryRequirementsInfo2 *info, VkMemoryRequirements2 *out) {
    Find(handle)->vkGetImageMemoryRequirements2(handle, info, out);
    ClearDedicatedPreference(out);
}
VKAPI_ATTR void VKAPI_CALL GetBufferRequirements(VkDevice handle, const VkBufferMemoryRequirementsInfo2 *info, VkMemoryRequirements2 *out) {
    Find(handle)->vkGetBufferMemoryRequirements2(handle, info, out);
    ClearDedicatedPreference(out);
}
VKAPI_ATTR void VKAPI_CALL GetDeviceImageRequirements(VkDevice handle, const VkDeviceImageMemoryRequirements *info, VkMemoryRequirements2 *out) {
    Find(handle)->vkGetDeviceImageMemoryRequirements(handle, info, out);
    ClearDedicatedPreference(out);
}
VKAPI_ATTR void VKAPI_CALL GetDeviceBufferRequirements(VkDevice handle, const VkDeviceBufferMemoryRequirements *info, VkMemoryRequirements2 *out) {
    Find(handle)->vkGetDeviceBufferMemoryRequirements(handle, info, out);
    ClearDedicatedPreference(out);
}

// Memory of a 32-bit program: allocated as a dma-buf, which the driver imports and which can be
// mapped at the address Wine chose.
struct PlacedMemory {
    int fd;
    VkDeviceSize size;
    void *address;
    bool coherent;
};
std::mutex placedMutex;
std::unordered_map<VkDeviceMemory, PlacedMemory> placedMemory;

int AllocateDmaBuffer(VkDeviceSize size, bool cached) {
    const int heap = ::open(cached ? "/dev/dma_heap/system" : "/dev/dma_heap/system-uncached", O_RDONLY | O_CLOEXEC);
    if (heap < 0) return -1;
    dma_heap_allocation_data request{};
    request.len = size;
    request.fd_flags = O_RDWR | O_CLOEXEC;
    const int result = ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &request);
    ::close(heap);
    return result ? -1 : static_cast<int>(request.fd);
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice handle, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *allocator, VkDeviceMemory *out) {
    Device &device = *Find(handle);
    if (!device.placedMaps) return device.vkAllocateMemory(handle, info, allocator, out);
    const auto flags = device.memory.memoryTypes[info->memoryTypeIndex].propertyFlags;
    bool ordinary = flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    for (auto *node = static_cast<const VkBaseInStructure *>(info->pNext); node; node = node->pNext) {
        switch (static_cast<int>(node->sType)) {
        case VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR:
        case VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID:
        case VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT:
        case VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO: ordinary = false; break;
        case VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO:
            if (reinterpret_cast<const VkMemoryDedicatedAllocateInfo *>(node)->image) ordinary = false;
            break;
        default: break;
        }
    }
    if (!ordinary) return device.vkAllocateMemory(handle, info, allocator, out);
    const int buffer = AllocateDmaBuffer(info->allocationSize, flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (buffer < 0) {
        Log("[VEXA][VK] dma-heap allocation of %llu bytes failed: %s\n", static_cast<unsigned long long>(info->allocationSize), std::strerror(errno));
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    VkImportMemoryFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, info->pNext, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fcntl(buffer, F_DUPFD_CLOEXEC, 0)};
    VkMemoryAllocateInfo patched = *info;
    patched.pNext = &import;
    const VkResult result = device.vkAllocateMemory(handle, &patched, allocator, out);
    if (result != VK_SUCCESS) { // The driver owns the duplicate only after success.
        ::close(import.fd);
        ::close(buffer);
        return result;
    }
    std::lock_guard lock(placedMutex);
    placedMemory[*out] = {buffer, info->allocationSize, nullptr, (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0};
    return result;
}

VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice handle, VkDeviceMemory memory, const VkAllocationCallbacks *allocator) {
    Device &device = *Find(handle);
    if (device.placedMaps && memory) {
        std::lock_guard lock(placedMutex);
        if (const auto found = placedMemory.find(memory); found != placedMemory.end()) {
            // Wine gives the address range back itself; it stays reserved until then.
            if (found->second.address)
                mmap(found->second.address, found->second.size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
            ::close(found->second.fd);
            placedMemory.erase(found);
        }
    }
    device.vkFreeMemory(handle, memory, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL MapMemory2(VkDevice handle, const VkMemoryMapInfoKHR *info, void **out) {
    Device &device = *Find(handle);
    void *address = nullptr;
    for (auto *node = static_cast<const VkBaseInStructure *>(info->pNext); node; node = node->pNext)
        if (static_cast<int>(node->sType) == VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT)
            address = reinterpret_cast<const VkMemoryMapPlacedInfoEXT *>(node)->pPlacedAddress;
    if (!(info->flags & VK_MEMORY_MAP_PLACED_BIT_EXT) || !address)
        return device.vkMapMemory(handle, info->memory, info->offset, info->size, 0, out);
    std::lock_guard lock(placedMutex);
    const auto found = placedMemory.find(info->memory);
    if (found == placedMemory.end()) {
        Log("[VEXA][VK] memory without a dma-buf cannot be mapped for a 32-bit program\n");
        return VK_ERROR_MEMORY_MAP_FAILED;
    }
    auto &memory = found->second;
    if (mmap(address, memory.size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, memory.fd, 0) == MAP_FAILED) {
        Log("[VEXA][VK] cannot map %llu bytes at %p: %s\n", static_cast<unsigned long long>(memory.size), address, std::strerror(errno));
        return VK_ERROR_MEMORY_MAP_FAILED;
    }
    memory.address = address;
    *out = static_cast<char *>(address) + info->offset;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL UnmapMemory2(VkDevice handle, const VkMemoryUnmapInfoKHR *info) {
    Device &device = *Find(handle);
    {
        std::lock_guard lock(placedMutex);
        if (const auto found = placedMemory.find(info->memory); found != placedMemory.end() && found->second.address) {
            void *reserved = mmap(found->second.address, found->second.size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
            found->second.address = nullptr;
            return reserved == MAP_FAILED ? VK_ERROR_MEMORY_MAP_FAILED : VK_SUCCESS;
        }
    }
    device.vkUnmapMemory(handle, info->memory);
    return VK_SUCCESS;
}

// Cached dma-bufs keep the CPU's view right through their own ioctl, since the driver does not know
// about our mapping.
bool SyncPlaced(const VkMappedMemoryRange &range, uint64_t flags) {
    std::lock_guard lock(placedMutex);
    const auto found = placedMemory.find(range.memory);
    if (found == placedMemory.end() || !found->second.address) return false;
    dma_buf_sync sync{flags};
    while (ioctl(found->second.fd, DMA_BUF_IOCTL_SYNC, &sync) && (errno == EINTR || errno == EAGAIN)) {}
    return true;
}
VKAPI_ATTR VkResult VKAPI_CALL FlushMemory(VkDevice handle, uint32_t count, const VkMappedMemoryRange *ranges) {
    Device &device = *Find(handle);
    if (!device.placedMaps) return device.vkFlushMappedMemoryRanges(handle, count, ranges);
    for (uint32_t i = 0; i < count; ++i)
        if (!SyncPlaced(ranges[i], DMA_BUF_SYNC_WRITE | DMA_BUF_SYNC_END))
            if (const VkResult result = device.vkFlushMappedMemoryRanges(handle, 1, ranges + i); result != VK_SUCCESS) return result;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL InvalidateMemory(VkDevice handle, uint32_t count, const VkMappedMemoryRange *ranges) {
    Device &device = *Find(handle);
    if (!device.placedMaps) return device.vkInvalidateMappedMemoryRanges(handle, count, ranges);
    for (uint32_t i = 0; i < count; ++i)
        if (!SyncPlaced(ranges[i], DMA_BUF_SYNC_READ | DMA_BUF_SYNC_START))
            if (const VkResult result = device.vkInvalidateMappedMemoryRanges(handle, 1, ranges + i); result != VK_SUCCESS) return result;
    return VK_SUCCESS;
}

// A buffer bound to imported memory has to say so when it is created.
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice handle, const VkBufferCreateInfo *info, const VkAllocationCallbacks *allocator, VkBuffer *out) {
    Device &device = *Find(handle);
    bool plain = device.placedMaps && !(info->flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT);
    for (auto *node = static_cast<const VkBaseInStructure *>(info->pNext); node && plain; node = node->pNext)
        if (node->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO) plain = false;
    if (!plain) return device.vkCreateBuffer(handle, info, allocator, out);
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, info->pNext, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
    VkBufferCreateInfo patched = *info;
    patched.pNext = &external;
    return device.vkCreateBuffer(handle, &patched, allocator, out);
}

// --- layouts ------------------------------------------------------------------------------------

// Our swapchain images are ordinary images, kept in GENERAL while the X server has them. Programs
// name the presentation layout, which only images of a real swapchain may have.
VkImageLayout Layout(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? VK_IMAGE_LAYOUT_GENERAL : layout;
}

template <class Barrier> const Barrier *WithoutPresentLayout(const Barrier *barriers, uint32_t count, std::vector<Barrier> &storage) {
    const auto present = [](const Barrier &barrier) {
        return barrier.oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR || barrier.newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    };
    if (std::none_of(barriers, barriers + count, present)) return barriers;
    storage.assign(barriers, barriers + count);
    for (auto &barrier : storage) {
        barrier.oldLayout = Layout(barrier.oldLayout);
        barrier.newLayout = Layout(barrier.newLayout);
    }
    return storage.data();
}

VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer commands, VkPipelineStageFlags source, VkPipelineStageFlags target, VkDependencyFlags flags,
                                              uint32_t memoryCount, const VkMemoryBarrier *memory, uint32_t bufferCount, const VkBufferMemoryBarrier *buffers,
                                              uint32_t imageCount, const VkImageMemoryBarrier *images) {
    std::vector<VkImageMemoryBarrier> storage;
    images = WithoutPresentLayout(images, imageCount, storage);
    Device *device = deviceCount.load(std::memory_order_acquire) == 1 ? onlyDevice.load(std::memory_order_acquire) : nullptr;
    (device ? device->vkCmdPipelineBarrier : REAL(vkCmdPipelineBarrier))(commands, source, target, flags, memoryCount, memory, bufferCount, buffers, imageCount, images);
}

VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier2(VkCommandBuffer commands, const VkDependencyInfo *info) {
    std::vector<VkImageMemoryBarrier2> storage;
    VkDependencyInfo patched = *info;
    patched.pImageMemoryBarriers = WithoutPresentLayout(info->pImageMemoryBarriers, info->imageMemoryBarrierCount, storage);
    Device *device = deviceCount.load(std::memory_order_acquire) == 1 ? onlyDevice.load(std::memory_order_acquire) : nullptr;
    (device ? device->vkCmdPipelineBarrier2 : REAL(vkCmdPipelineBarrier2))(commands, &patched);
}

// --- lookup -------------------------------------------------------------------------------------

struct Entry {
    const char *name;
    void *function;
};
#define OWN(name, function) Entry{name, reinterpret_cast<void *>(function)}

const Entry kInstanceEntries[] = {
    OWN("vkCreateInstance", CreateInstance),
    OWN("vkEnumerateInstanceExtensionProperties", EnumerateInstanceExtensions),
    OWN("vkCreateXlibSurfaceKHR", CreateXlibSurface),
    OWN("vkCreateXcbSurfaceKHR", CreateXcbSurface),
    OWN("vkCreateHeadlessSurfaceEXT", CreateHeadlessSurface),
    OWN("vkGetPhysicalDeviceXlibPresentationSupportKHR", XlibPresentation),
    OWN("vkGetPhysicalDeviceXcbPresentationSupportKHR", XcbPresentation),
    OWN("vkEnumerateDeviceExtensionProperties", EnumerateDeviceExtensions),
    OWN("vkGetPhysicalDeviceFeatures2", GetFeatures2),
    OWN("vkGetPhysicalDeviceFeatures2KHR", GetFeatures2),
    OWN("vkGetPhysicalDeviceProperties2", GetProperties2),
    OWN("vkGetPhysicalDeviceProperties2KHR", GetProperties2),
    OWN("vkCreateDevice", CreateDevice),
    OWN("vkGetInstanceProcAddr", vkGetInstanceProcAddr),
};

// Provided even where the driver has no such function.
const Entry kPlacedEntries[] = {
    OWN("vkMapMemory2KHR", MapMemory2), OWN("vkUnmapMemory2KHR", UnmapMemory2),
    OWN("vkMapMemory2", MapMemory2), OWN("vkUnmapMemory2", UnmapMemory2),
};

const Entry kDeviceEntries[] = {
    OWN("vkGetDeviceProcAddr", vkGetDeviceProcAddr),
    OWN("vkDestroyDevice", DestroyDevice),
    OWN("vkCreateShaderModule", CreateShaderModule),
    OWN("vkCreateGraphicsPipelines", CreateGraphicsPipelines),
    OWN("vkCreateComputePipelines", CreateComputePipelines),
    OWN("vkCreateImageView", CreateImageView),
    OWN("vkDestroyImageView", DestroyImageView),
    OWN("vkGetImageMemoryRequirements2", GetImageRequirements),
    OWN("vkGetImageMemoryRequirements2KHR", GetImageRequirements),
    OWN("vkGetBufferMemoryRequirements2", GetBufferRequirements),
    OWN("vkGetBufferMemoryRequirements2KHR", GetBufferRequirements),
    OWN("vkGetDeviceImageMemoryRequirements", GetDeviceImageRequirements),
    OWN("vkGetDeviceImageMemoryRequirementsKHR", GetDeviceImageRequirements),
    OWN("vkGetDeviceBufferMemoryRequirements", GetDeviceBufferRequirements),
    OWN("vkGetDeviceBufferMemoryRequirementsKHR", GetDeviceBufferRequirements),
    OWN("vkAllocateMemory", AllocateMemory),
    OWN("vkFreeMemory", FreeMemory),
    OWN("vkFlushMappedMemoryRanges", FlushMemory),
    OWN("vkInvalidateMappedMemoryRanges", InvalidateMemory),
    OWN("vkCreateBuffer", CreateBuffer),
    OWN("vkCmdPipelineBarrier", CmdPipelineBarrier),
    OWN("vkCmdPipelineBarrier2", CmdPipelineBarrier2),
    OWN("vkCmdPipelineBarrier2KHR", CmdPipelineBarrier2),
};

template <size_t N> void *Lookup(const Entry (&entries)[N], const char *name) {
    for (const auto &entry : entries)
        if (!std::strcmp(entry.name, name)) return entry.function;
    return nullptr;
}

// Ours, if the driver knows the function at all: a missing one must stay missing.
void *DeviceFunction(const char *name, void *real) {
    if (!real) return nullptr;
    if (void *own = Lookup(kDeviceEntries, name)) return own;
    if (void *own = Vexa_X11VulkanGetProcAddr(name)) return own;
    return real;
}

// --- VSync --------------------------------------------------------------------------------------
//
// The X server takes a frame at any time and shows the newest one, so a swapchain is by nature what
// Vulkan calls immediate. x11/vulkan_wsi.cpp knows only one mode, FIFO. Here programs see both, and
// presents of a FIFO swapchain wait for the display's rate, unless the player turned VSync off.

std::mutex paceMutex;
std::unordered_map<VkSwapchainKHR, VkPresentModeKHR> presentModes;

template <class T> T *Chained(const void *next, VkStructureType type) {
    for (auto *entry = static_cast<const VkBaseInStructure *>(next); entry; entry = entry->pNext)
        if (entry->sType == type) return const_cast<T *>(reinterpret_cast<const T *>(entry));
    return nullptr;
}

bool VsyncOff() {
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

double RefreshRate() {
    static const double rate = [] {
        const char *value = std::getenv("VEXA_REFRESH_RATE");
        return value ? std::atof(value) : 0.0;
    }();
    return rate;
}

Vexa::X11::PerformanceHints performanceHints;

// Called with paceMutex held: the presents of a process share one display.
void Pace() {
    const double rate = RefreshRate();
    if (rate < 20 || VsyncOff()) return;
    static std::chrono::steady_clock::time_point previous{};
    const auto period = std::chrono::nanoseconds(static_cast<int64_t>(1e9 / rate));
    const auto due = previous + period, now = std::chrono::steady_clock::now();
    if (now < due) std::this_thread::sleep_until(due);
    // A late frame starts a new rhythm instead of letting the next ones catch up.
    previous = now > due + period / 4 ? now : due;
}

VKAPI_ATTR VkResult VKAPI_CALL SurfacePresentModes(VkPhysicalDevice device, VkSurfaceKHR surface, uint32_t *count, VkPresentModeKHR *out) {
    uint32_t ignored = 0;
    const VkResult result = Wsi<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>("vkGetPhysicalDeviceSurfacePresentModesKHR")(device, surface, &ignored, nullptr);
    if (result < 0) return result;
    return Return(std::vector{VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}, count, out);
}

VKAPI_ATTR VkResult VKAPI_CALL SurfaceCapabilities2(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR *info, VkSurfaceCapabilities2KHR *out) {
    const auto real = Wsi<PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR>("vkGetPhysicalDeviceSurfaceCapabilities2KHR");
    auto *asked = Chained<VkSurfacePresentModeEXT>(info->pNext, VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_EXT);
    if (!asked || asked->presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR) return real(device, info, out);
    asked->presentMode = VK_PRESENT_MODE_FIFO_KHR;
    const VkResult result = real(device, info, out);
    asked->presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    auto *compatible = Chained<VkSurfacePresentModeCompatibilityEXT>(out->pNext, VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_EXT);
    if (result >= 0 && compatible && compatible->pPresentModes && compatible->presentModeCount)
        compatible->pPresentModes[0] = VK_PRESENT_MODE_IMMEDIATE_KHR;
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    const auto real = Wsi<PFN_vkCreateSwapchainKHR>("vkCreateSwapchainKHR");
    if (info->presentMode != VK_PRESENT_MODE_FIFO_KHR && info->presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR) return VK_ERROR_INITIALIZATION_FAILED;
    VkSwapchainCreateInfoKHR patched = *info;
    patched.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    auto *listed = Chained<VkSwapchainPresentModesCreateInfoEXT>(info->pNext, VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT);
    const VkPresentModeKHR *modes = listed ? listed->pPresentModes : nullptr;
    std::vector<VkPresentModeKHR> fifo(listed ? listed->presentModeCount : 0, VK_PRESENT_MODE_FIFO_KHR);
    if (modes) listed->pPresentModes = fifo.data();
    const VkResult result = real(device, &patched, allocator, out);
    if (modes) listed->pPresentModes = modes;
    if (result == VK_SUCCESS) {
        std::lock_guard lock(paceMutex);
        presentModes[*out] = info->presentMode;
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *allocator) {
    {
        std::lock_guard lock(paceMutex);
        presentModes.erase(swapchain);
    }
    Wsi<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(device, swapchain, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresent(VkQueue queue, const VkPresentInfoKHR *info) {
    static const auto real = Wsi<PFN_vkQueuePresentKHR>("vkQueuePresentKHR");
    auto *switched = Chained<VkSwapchainPresentModeInfoEXT>(info->pNext, VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT);
    const VkPresentModeKHR *modes = switched ? switched->pPresentModes : nullptr;
    {
        std::lock_guard lock(paceMutex);
        bool fifo = false;
        for (uint32_t i = 0; i < info->swapchainCount; ++i) {
            auto &mode = presentModes[info->pSwapchains[i]];
            if (modes && i < switched->swapchainCount) mode = modes[i];
            fifo |= mode == VK_PRESENT_MODE_FIFO_KHR;
        }
        static std::chrono::steady_clock::time_point released{};
        if (released.time_since_epoch().count()) performanceHints.Frame(std::chrono::steady_clock::now() - released, RefreshRate());
        if (fifo) Pace();
        released = std::chrono::steady_clock::now();
    }
    if (!modes) return real(queue, info);
    const std::vector<VkPresentModeKHR> fifo(switched->swapchainCount, VK_PRESENT_MODE_FIFO_KHR);
    switched->pPresentModes = fifo.data();
    const VkResult result = real(queue, info);
    switched->pPresentModes = modes;
    return result;
}

void *Presentation(const char *name) {
    static constexpr std::pair<const char *, void *(*)()> kEntries[] = {
        {"vkGetPhysicalDeviceSurfacePresentModesKHR", [] { return reinterpret_cast<void *>(SurfacePresentModes); }},
        {"vkGetPhysicalDeviceSurfaceCapabilities2KHR", [] { return reinterpret_cast<void *>(SurfaceCapabilities2); }},
        {"vkCreateSwapchainKHR", [] { return reinterpret_cast<void *>(CreateSwapchain); }},
        {"vkDestroySwapchainKHR", [] { return reinterpret_cast<void *>(DestroySwapchain); }},
        {"vkQueuePresentKHR", [] { return reinterpret_cast<void *>(QueuePresent); }},
    };
    for (const auto &[entry, function] : kEntries)
        if (!std::strcmp(entry, name)) return function();
    return Vexa_X11VulkanGetProcAddr(name);
}

// The bridge's surface and swapchain functions replace Android's in every case.
bool IsPresentation(const char *name) {
    return std::strstr(name, "Swapchain") || std::strstr(name, "Surface") || std::strstr(name, "AcquireNextImage") || !std::strcmp(name, "vkQueuePresentKHR");
}

} // namespace

extern "C" __attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    if (void *own = Lookup(kInstanceEntries, name)) return reinterpret_cast<PFN_vkVoidFunction>(own);
    const auto real = REAL(vkGetInstanceProcAddr);
    if (!real) return nullptr;
    if (instance && IsPresentation(name))
        if (void *own = Presentation(name)) return reinterpret_cast<PFN_vkVoidFunction>(own);
    if (instance)
        if (void *own = Lookup(kPlacedEntries, name)) return reinterpret_cast<PFN_vkVoidFunction>(own);
    return reinterpret_cast<PFN_vkVoidFunction>(DeviceFunction(name, reinterpret_cast<void *>(real(instance, name))));
}

extern "C" __attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice handle, const char *name) {
    const auto real = REAL(vkGetDeviceProcAddr);
    if (!real) return nullptr;
    if (IsPresentation(name))
        if (void *own = Presentation(name)) return reinterpret_cast<PFN_vkVoidFunction>(own);
    if (const Device *device = Find(handle); device && device->placedMaps)
        if (void *own = Lookup(kPlacedEntries, name)) return reinterpret_cast<PFN_vkVoidFunction>(own);
    return reinterpret_cast<PFN_vkVoidFunction>(DeviceFunction(name, reinterpret_cast<void *>(real(handle, name))));
}

// Programs that link to the library by name look these up directly.
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator, VkInstance *out) {
    return CreateInstance(info, allocator, out);
}
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count, VkExtensionProperties *out) {
    return EnumerateInstanceExtensions(layer, count, out);
}
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *version) {
    const auto real = REAL(vkEnumerateInstanceVersion);
    return real ? real(version) : VK_ERROR_INITIALIZATION_FAILED;
}
extern "C" __attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *count, VkLayerProperties *out) {
    const auto real = REAL(vkEnumerateInstanceLayerProperties);
    return real ? real(count, out) : VK_ERROR_INITIALIZATION_FAILED;
}
