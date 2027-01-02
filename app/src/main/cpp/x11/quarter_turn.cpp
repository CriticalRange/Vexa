#include "quarter_turn.h"

namespace Vexa::X11 {
namespace {
constexpr uint32_t kVertex[] = {
#include "quarter_turn.vert.inc"
};
constexpr uint32_t kFragment[] = {
#include "quarter_turn.frag.inc"
};
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
} // namespace

#define VK(name) reinterpret_cast<PFN_##name>(load_(#name))

bool QuarterTurn::Create(VkDevice device, Loader load, uint32_t width, uint32_t height, uint32_t images, VkFormat from) {
    Destroy();
    device_ = device;
    load_ = load;
    width_ = width;
    height_ = height;
    from_ = from;

    VkAttachmentDescription target{};
    target.format = kFormat;
    target.samples = VK_SAMPLE_COUNT_1_BIT;
    target.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    target.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    target.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    target.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    target.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    target.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color;
    VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass.attachmentCount = 1;
    pass.pAttachments = &target;
    pass.subpassCount = 1;
    pass.pSubpasses = &subpass;
    if (VK(vkCreateRenderPass)(device, &pass, nullptr, &pass_) != VK_SUCCESS) return false;

    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = 1;
    set.pBindings = &binding;
    if (VK(vkCreateDescriptorSetLayout)(device, &set, nullptr, &setLayout_) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &setLayout_;
    if (VK(vkCreatePipelineLayout)(device, &layout, nullptr, &layout_) != VK_SUCCESS) return false;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, images};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = images;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    if (VK(vkCreateDescriptorPool)(device, &pool, nullptr, &pool_) != VK_SUCCESS) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    VkShaderModule modules[2]{};
    bool good = true;
    for (int n = 0; n < 2; ++n) {
        VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        code.codeSize = n ? sizeof kFragment : sizeof kVertex;
        code.pCode = n ? kFragment : kVertex;
        good = good && VK(vkCreateShaderModule)(device, &code, nullptr, &modules[n]) == VK_SUCCESS;
        stages[n].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[n].stage = n ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[n].module = modules[n];
        stages[n].pName = "main";
    }
    const VkViewport viewport{0, 0, float(height), float(width), 0, 1};
    const VkRect2D scissor{{0, 0}, {height, width}};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo area{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    area.viewportCount = area.scissorCount = 1;
    area.pViewports = &viewport;
    area.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState write{};
    write.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &write;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline.stageCount = 2;
    pipeline.pStages = stages;
    pipeline.pVertexInputState = &input;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &area;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &samples;
    pipeline.pColorBlendState = &blend;
    pipeline.layout = layout_;
    pipeline.renderPass = pass_;
    good = good && VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pipeline_) == VK_SUCCESS;
    for (auto shader : modules) if (shader) VK(vkDestroyShaderModule)(device, shader, nullptr);
    return good;
}

bool QuarterTurn::Record(VkCommandBuffer commands, VkImage from, VkImage to) {
    VkImageView views[2]{};
    for (int n = 0; n < 2; ++n) {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = n ? to : from;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = n ? kFormat : from_;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (VK(vkCreateImageView)(device_, &view, nullptr, &views[n]) != VK_SUCCESS) return false;
        views_.push_back(views[n]);
    }
    VkFramebufferCreateInfo frame{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    frame.renderPass = pass_;
    frame.attachmentCount = 1;
    frame.pAttachments = &views[1];
    frame.width = height_;
    frame.height = width_;
    frame.layers = 1;
    VkFramebuffer target{};
    if (VK(vkCreateFramebuffer)(device_, &frame, nullptr, &target) != VK_SUCCESS) return false;
    targets_.push_back(target);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &setLayout_;
    VkDescriptorSet set{};
    if (VK(vkAllocateDescriptorSets)(device_, &allocate, &set) != VK_SUCCESS) return false;
    const VkDescriptorImageInfo source{VK_NULL_HANDLE, views[0], VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &source;
    VK(vkUpdateDescriptorSets)(device_, 1, &write, 0, nullptr);

    VkMemoryBarrier drawn{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    drawn.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    drawn.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VK(vkCmdPipelineBarrier)(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &drawn, 0, nullptr, 0, nullptr);
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass_;
    begin.framebuffer = target;
    begin.renderArea.extent = {height_, width_};
    VK(vkCmdBeginRenderPass)(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    VK(vkCmdBindPipeline)(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    VK(vkCmdBindDescriptorSets)(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
    VK(vkCmdDraw)(commands, 3, 1, 0, 0);
    VK(vkCmdEndRenderPass)(commands);
    return true;
}

void QuarterTurn::Destroy() {
    if (!device_) return;
    for (auto target : targets_) VK(vkDestroyFramebuffer)(device_, target, nullptr);
    for (auto view : views_) VK(vkDestroyImageView)(device_, view, nullptr);
    targets_.clear();
    views_.clear();
    if (pipeline_) VK(vkDestroyPipeline)(device_, pipeline_, nullptr);
    if (pool_) VK(vkDestroyDescriptorPool)(device_, pool_, nullptr);
    if (layout_) VK(vkDestroyPipelineLayout)(device_, layout_, nullptr);
    if (setLayout_) VK(vkDestroyDescriptorSetLayout)(device_, setLayout_, nullptr);
    if (pass_) VK(vkDestroyRenderPass)(device_, pass_, nullptr);
    pipeline_ = {};
    pool_ = {};
    layout_ = {};
    setLayout_ = {};
    pass_ = {};
    device_ = {};
}
} // namespace Vexa::X11
