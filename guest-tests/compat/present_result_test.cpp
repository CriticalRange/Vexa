#include <cassert>
#include <initializer_list>
#include "../../third_party/FEX/External/Vulkan-Headers/include/vulkan/vulkan_core.h"
#include "../../app/src/main/cpp/x11/present_result.h"
int main() {
    using Vexa::X11::MergePresentResult;
    for (auto lesser : {VK_SUCCESS, VK_SUBOPTIMAL_KHR, VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_SURFACE_LOST_KHR}) {
        assert(MergePresentResult(VK_ERROR_DEVICE_LOST, lesser) == VK_ERROR_DEVICE_LOST);
        assert(MergePresentResult(lesser, VK_ERROR_DEVICE_LOST) == VK_ERROR_DEVICE_LOST);
    }
    assert(MergePresentResult(VK_ERROR_SURFACE_LOST_KHR, VK_ERROR_OUT_OF_DATE_KHR) == VK_ERROR_SURFACE_LOST_KHR);
    assert(MergePresentResult(VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_SURFACE_LOST_KHR) == VK_ERROR_SURFACE_LOST_KHR);
    assert(MergePresentResult(VK_SUBOPTIMAL_KHR, VK_SUCCESS) == VK_SUBOPTIMAL_KHR);
}
