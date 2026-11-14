#pragma once

// Include Vulkan declarations first. Keep fatal errors independent of the
// order of swapchains in a vkQueuePresentKHR batch.
namespace Vexa::X11 {
inline VkResult MergePresentResult(VkResult current, VkResult next) {
    const auto priority = [](VkResult value) {
        switch (value) {
        case VK_ERROR_DEVICE_LOST: return 7;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return 6;
        case VK_ERROR_SURFACE_LOST_KHR: return 5;
        case VK_ERROR_OUT_OF_DATE_KHR: return 4;
        case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT: return 3;
        case VK_SUBOPTIMAL_KHR: return 1;
        case VK_SUCCESS: return 0;
        default: return 2;
        }
    };
    return priority(next) > priority(current) ? next : current;
}
}
