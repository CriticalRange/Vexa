#pragma once
// Draws a frame turned by a quarter into another image. Phone panels are upright and games are
// not; the display hardware of a Mali-G720 phone turns a layer only some 64 times a second, but
// shows one that is turned already at the panel's 144 Hz.
#include <vector>
#include <vulkan/vulkan.h>

namespace Vexa::X11 {
class QuarterTurn {
public:
    using Loader = PFN_vkVoidFunction (*)(const char *name);
    QuarterTurn() = default;
    QuarterTurn(const QuarterTurn &) = delete;
    QuarterTurn &operator=(const QuarterTurn &) = delete;
    ~QuarterTurn() { Destroy(); }

    /// `width` x `height` is the frame's size and `from` its format; what is drawn into is R8G8B8A8_UNORM.
    bool Create(VkDevice device, Loader load, uint32_t width, uint32_t height, uint32_t images, VkFormat from = VK_FORMAT_R8G8B8A8_UNORM);
    /// Records the drawing of `from` (GENERAL layout) into `to`, which is `height` x `width` and ends in GENERAL.
    bool Record(VkCommandBuffer commands, VkImage from, VkImage to);
    void Destroy();

private:
    VkDevice device_{};
    Loader load_{};
    uint32_t width_ = 0, height_ = 0;
    VkFormat from_{};
    VkRenderPass pass_{};
    VkDescriptorSetLayout setLayout_{};
    VkPipelineLayout layout_{};
    VkDescriptorPool pool_{};
    VkPipeline pipeline_{};
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> targets_;
};
} // namespace Vexa::X11
