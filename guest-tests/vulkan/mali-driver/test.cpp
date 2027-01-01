// Driver bugs of ARM's Mali that VEXA's Vulkan library (protonvexa/vulkan_loader.cpp) works around.
// Runs each case in a process of its own, since some of them crash the driver:
//   ./test [path of libvexavulkan.so, otherwise the phone's own libvulkan.so] [only this case]
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "shaders.h"

#define FUNCTIONS(X) \
    X(vkCreateDevice) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFeatures) X(vkGetDeviceQueue) X(vkCreateImage) \
    X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) \
    X(vkMapMemory) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkResetCommandPool) X(vkTrimCommandPool) X(vkAllocateCommandBuffers) \
    X(vkFreeCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) \
    X(vkCmdBeginRendering) X(vkCmdEndRendering) X(vkCmdBindPipeline) X(vkCmdDraw) X(vkCmdSetViewport) X(vkCmdSetScissor) \
    X(vkCmdCopyImageToBuffer) X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkCreateShaderModule) X(vkCreatePipelineLayout) \
    X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCreatePipelineCache) X(vkEnumerateDeviceExtensionProperties)
#define DECLARE(name) PFN_##name name;
FUNCTIONS(DECLARE)
#define CHECK(x) do { const int r_ = (x); if (r_) { printf("line %d: %d ", __LINE__, r_); fflush(stdout); _exit(3); } } while (0)

VkDevice device;
VkPhysicalDevice physical;
VkPhysicalDeviceFeatures features;
VkQueue queue;
bool tileImage;
VkBuffer buffer;
void *mapped;
VkPipelineLayout layout;

uint32_t MemoryType(uint32_t allowed, VkMemoryPropertyFlags wanted) {
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if (allowed >> i & 1 && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    CHECK(1);
    return 0;
}

void Start(const char *path) {
    void *library = dlopen(path, RTLD_NOW);
    if (!library) { printf("%s ", dlerror()); _exit(3); }
    const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance"));
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    VkInstance instance;
    CHECK(create(&info, nullptr, &instance));
#define LOAD(name) if (!(name = reinterpret_cast<PFN_##name>(get(instance, #name)))) { printf("no %s ", #name); _exit(3); }
    FUNCTIONS(LOAD)
    uint32_t count = 1;
    vkEnumeratePhysicalDevices(instance, &count, &physical);
    vkGetPhysicalDeviceFeatures(physical, &features);
    const float priority = 1;
    VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    VkPhysicalDeviceVulkan13Features modern{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    modern.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures enabled{};
    enabled.geometryShader = features.geometryShader;
    enabled.dualSrcBlend = features.dualSrcBlend;
    VkDeviceCreateInfo made{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &modern};
    uint32_t extensionCount = 0;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, nullptr);
    std::vector<VkExtensionProperties> extensions(extensionCount);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &extensionCount, extensions.data());
    const char *extension = VK_EXT_SHADER_TILE_IMAGE_EXTENSION_NAME;
    VkPhysicalDeviceShaderTileImageFeaturesEXT tile{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TILE_IMAGE_FEATURES_EXT, nullptr, VK_TRUE};
    for (const auto &entry : extensions) tileImage |= !std::strcmp(entry.extensionName, extension);
    if (tileImage) {
        modern.pNext = &tile;
        made.enabledExtensionCount = 1;
        made.ppEnabledExtensionNames = &extension;
    }
    made.queueCreateInfoCount = 1;
    made.pQueueCreateInfos = &queues;
    made.pEnabledFeatures = &enabled;
    CHECK(vkCreateDevice(physical, &made, nullptr, &device));
    vkGetDeviceQueue(device, 0, 0, &queue);
    VkBufferCreateInfo plain{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    plain.size = 1 << 20;
    plain.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    CHECK(vkCreateBuffer(device, &plain, nullptr, &buffer));
    VkMemoryRequirements needs;
    vkGetBufferMemoryRequirements(device, buffer, &needs);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, needs.size,
        MemoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(device, &allocate, nullptr, &memory));
    CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    VkPipelineLayoutCreateInfo empty{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    CHECK(vkCreatePipelineLayout(device, &empty, nullptr, &layout));
}

struct Target {
    VkFormat format;
    uint32_t size;
    VkImage image{};
    VkDeviceMemory memory{};
    VkImageView view{};

    Target(VkFormat format, uint32_t size) : format(format), size(size) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {size, size, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        CHECK(vkCreateImage(device, &info, nullptr, &image));
        VkMemoryRequirements needs;
        vkGetImageMemoryRequirements(device, image, &needs);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, needs.size,
                                      MemoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        CHECK(vkAllocateMemory(device, &allocate, nullptr, &memory));
        CHECK(vkBindImageMemory(device, image, memory, 0));
        view = View();
    }
    VkImageView View() const {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, image, VK_IMAGE_VIEW_TYPE_2D, format, {},
                                   {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkImageView result;
        CHECK(vkCreateImageView(device, &info, nullptr, &result));
        return result;
    }
    void Destroy() {
        vkDestroyImageView(device, view, nullptr);
        vkDestroyImage(device, image, nullptr);
        vkFreeMemory(device, memory, nullptr);
    }
};

// A classic render pass with a framebuffer, in place of dynamic rendering.
struct Pass {
    VkRenderPass pass{};
    VkFramebuffer framebuffer{};

    explicit Pass(VkFormat format) {
        VkAttachmentDescription color{0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL};
        const VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_GENERAL};
        VkSubpassDescription subpass{};
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = info.subpassCount = 1;
        info.pAttachments = &color;
        info.pSubpasses = &subpass;
        CHECK(vkCreateRenderPass(device, &info, nullptr, &pass));
    }
    void Frame(const Target &target) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, pass, 1, &target.view, target.size, target.size, 1};
        CHECK(vkCreateFramebuffer(device, &info, nullptr, &framebuffer));
    }
};

VkPipeline Pipeline(VkFormat format, const std::vector<uint32_t> *geometry = nullptr, const VkPipelineColorBlendAttachmentState *state = nullptr, VkRenderPass pass = VK_NULL_HANDLE,
                    const std::vector<uint32_t> &fragment = color_frag, VkPipelineCache cache = VK_NULL_HANDLE) {
    VkPipelineShaderStageCreateInfo stages[3]{};
    uint32_t count = 0;
    const auto add = [&](const std::vector<uint32_t> &code, VkShaderStageFlagBits stage) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, code.size() * 4, code.data()};
        stages[count] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, stage, {}, "main", nullptr};
        CHECK(vkCreateShaderModule(device, &info, nullptr, &stages[count++].module));
    };
    add(full_vert, VK_SHADER_STAGE_VERTEX_BIT);
    if (geometry) add(*geometry, VK_SHADER_STAGE_GEOMETRY_BIT);
    add(fragment, VK_SHADER_STAGE_FRAGMENT_BIT);
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState all{};
    all.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = state ? state : &all;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, states};
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, pass ? nullptr : &rendering};
    info.renderPass = pass;
    info.stageCount = count;
    info.pStages = stages;
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    VkPipeline result;
    CHECK(vkCreateGraphicsPipelines(device, cache, 1, &info, nullptr, &result));
    return result;
}

VkCommandPool Pool() {
    VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
    VkCommandPool result;
    CHECK(vkCreateCommandPool(device, &info, nullptr, &result));
    return result;
}

VkCommandBuffer Commands(VkCommandPool pool) {
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer result;
    CHECK(vkAllocateCommandBuffers(device, &info, &result));
    return result;
}

void Begin(VkCommandBuffer commands) {
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    CHECK(vkBeginCommandBuffer(commands, &info));
}

void Draw(VkCommandBuffer commands, const Target &target, VkPipeline pipeline, const Pass *pass = nullptr, VkClearColorValue clear = {}) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, target.image,
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    const auto all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    vkCmdPipelineBarrier(commands, all, all, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, nullptr, target.view, VK_IMAGE_LAYOUT_GENERAL};
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = clear;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent = {target.size, target.size};
    rendering.layerCount = rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    const VkClearValue black{};
    const VkRenderPassBeginInfo classic{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass ? pass->pass : VK_NULL_HANDLE,
                                        pass ? pass->framebuffer : VK_NULL_HANDLE, rendering.renderArea, 1, &black};
    if (pass) vkCmdBeginRenderPass(commands, &classic, VK_SUBPASS_CONTENTS_INLINE);
    else vkCmdBeginRendering(commands, &rendering);
    const VkViewport viewport{0, 0, float(target.size), float(target.size), 0, 1};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &rendering.renderArea);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdDraw(commands, 3, 1, 0, 0);
    if (pass) vkCmdEndRenderPass(commands);
    else vkCmdEndRendering(commands);
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(commands, all, all, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {target.size, target.size, 1};
    vkCmdCopyImageToBuffer(commands, target.image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &region);
}

void Submit(VkCommandBuffer commands) {
    CHECK(vkEndCommandBuffer(commands));
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.commandBufferCount = 1;
    info.pCommandBuffers = &commands;
    CHECK(vkQueueSubmit(queue, 1, &info, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
}

// How many pixels of an R32G32_SFLOAT or RGBA8 target have the color, as far as the mask lets through.
int Wrong(const Target &target, uint32_t mask = 15) {
    static constexpr float expected[]{.25f, .5f, .75f, 1};
    int wrong = 0;
    for (uint32_t i = 0; i < target.size * target.size; ++i) {
        bool good = true;
        for (int c = 0; c < (target.format == VK_FORMAT_R32G32_SFLOAT ? 2 : 4); ++c) {
            const float value = target.format == VK_FORMAT_R32G32_SFLOAT ? static_cast<float *>(mapped)[i * 2 + c]
                                                                        : static_cast<uint8_t *>(mapped)[i * 4 + c] / 255.0f;
            good &= std::fabs(value - (mask >> c & 1 ? expected[c] : 0)) < .01f;
        }
        wrong += !good;
    }
    return wrong;
}

// Draws to one view, destroys it, and draws to a view of another format with the same handle.
// "between" gets the pool and its used command buffer, and returns the one for the second drawing.
int Recycled(const std::function<VkCommandBuffer(VkCommandPool, VkCommandBuffer)> &between, bool beginEarly = false,
             VkFormat format = VK_FORMAT_R32G32_SFLOAT) {
    const VkPipeline first = Pipeline(VK_FORMAT_R8G8B8A8_UNORM), second = Pipeline(format);
    const VkCommandPool pool = Pool();
    Target a(VK_FORMAT_R8G8B8A8_UNORM, 256);
    VkCommandBuffer commands = Commands(pool);
    Begin(commands);
    Draw(commands, a, first);
    Submit(commands);
    if (Wrong(a)) { printf("first drawing is wrong "); return 1; }
    const VkImageView old = a.view;
    Target b(format, 64);
    vkDestroyImageView(device, b.view, nullptr);
    if (beginEarly) { commands = between(pool, commands); Begin(commands); }
    a.Destroy();
    int tries = 0;
    do b.view = b.View(); while (b.view != old && ++tries < 64);
    printf("%s ", b.view == old ? "same handle," : "new handle,");
    if (!beginEarly) { commands = between(pool, commands); Begin(commands); }
    std::memset(mapped, 0, 1 << 20);
    Draw(commands, b, second);
    Submit(commands);
    const int wrong = Wrong(b);
    printf("%d of %u pixels wrong ", wrong, b.size * b.size);
    return wrong != 0;
}

// The same with a classic render pass. Only the framebuffer's handle comes back if the views are kept.
int RecycledFramebuffer(bool keepViews) {
    Pass one(VK_FORMAT_R8G8B8A8_UNORM), two(VK_FORMAT_R32G32_SFLOAT);
    const VkPipeline first = Pipeline(VK_FORMAT_R8G8B8A8_UNORM, nullptr, nullptr, one.pass);
    const VkPipeline second = Pipeline(VK_FORMAT_R32G32_SFLOAT, nullptr, nullptr, two.pass);
    const VkCommandPool pool = Pool();
    const VkCommandBuffer commands = Commands(pool);
    Target a(VK_FORMAT_R8G8B8A8_UNORM, 256), b(VK_FORMAT_R32G32_SFLOAT, 64);
    one.Frame(a);
    Begin(commands);
    Draw(commands, a, first, &one);
    Submit(commands);
    if (Wrong(a)) { printf("first drawing is wrong "); return 1; }
    const VkImageView old = a.view;
    vkDestroyFramebuffer(device, one.framebuffer, nullptr);
    if (!keepViews) {
        vkDestroyImageView(device, b.view, nullptr);
        a.Destroy();
        int tries = 0;
        do b.view = b.View(); while (b.view != old && ++tries < 64);
    }
    int tries = 0;
    do two.Frame(b); while (two.framebuffer != one.framebuffer && ++tries < 64);
    printf("%s view, %s framebuffer, ", b.view == old ? "same" : "new", two.framebuffer == one.framebuffer ? "same" : "new");
    std::memset(mapped, 0, 1 << 20);
    Begin(commands);
    Draw(commands, b, second, &two);
    Submit(commands);
    const int wrong = Wrong(b);
    printf("%d of %u pixels wrong ", wrong, b.size * b.size);
    return wrong != 0;
}

// Every disabled blend state with leftover dual-source factors.
int BlendSweep(bool classic) {
    int count = 0;
    for (const VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R16G16B16A16_SFLOAT,
                                  VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R8_UNORM}) {
        const VkRenderPass pass = classic ? Pass(format).pass : VK_NULL_HANDLE;
        for (int source = VK_BLEND_FACTOR_SRC1_COLOR - 1; source <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA; ++source)
            for (int target = VK_BLEND_FACTOR_SRC1_COLOR - 1; target <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA; ++target)
                for (uint32_t mask = 0; mask < 16; ++mask) {
                    const auto factor = [](int f) { return f < VK_BLEND_FACTOR_SRC1_COLOR ? VK_BLEND_FACTOR_ONE : VkBlendFactor(f); };
                    const VkPipelineColorBlendAttachmentState state{VK_FALSE, factor(source), factor(target), VK_BLEND_OP_ADD,
                                                                    factor(source), factor(target), VK_BLEND_OP_ADD, mask};
                    vkDestroyPipeline(device, Pipeline(format, nullptr, &state, pass), nullptr);
                    ++count;
                }
    }
    printf("%d pipelines ", count);
    return 0;
}

int Picture(const std::vector<uint32_t> *geometry, const VkPipelineColorBlendAttachmentState *state, VkFormat format = VK_FORMAT_R8G8B8A8_UNORM) {
    const VkPipeline pipeline = Pipeline(format, geometry, state);
    Target target(format, 64);
    const VkCommandBuffer commands = Commands(Pool());
    Begin(commands);
    Draw(commands, target, pipeline);
    Submit(commands);
    const int wrong = Wrong(target, state ? state->colorWriteMask : 15);
    printf("%d pixels wrong ", wrong);
    return wrong != 0;
}

int Blend(VkBlendFactor factor, VkColorComponentFlags mask, VkFormat format = VK_FORMAT_R32G32_SFLOAT, VkBool32 enabled = VK_FALSE) {
    VkPipelineColorBlendAttachmentState state{};
    state.blendEnable = enabled;
    state.srcColorBlendFactor = enabled ? VK_BLEND_FACTOR_ONE : factor;
    state.dstColorBlendFactor = factor;
    state.srcAlphaBlendFactor = enabled ? VK_BLEND_FACTOR_ONE : factor;
    state.dstAlphaBlendFactor = factor;
    state.colorWriteMask = mask;
    return Picture(nullptr, &state, format);
}

// Draws the color that is already there, so nothing may change. The pipeline is in a cache that has
// seen the same shader for another format.
int TileImage(bool cached) {
    if (!tileImage) { printf("VK_EXT_shader_tile_image not available "); return 0; }
    VkPipelineCache cache{};
    const VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (cached) CHECK(vkCreatePipelineCache(device, &info, nullptr, &cache));
    int failed = 0;
    for (const VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_A2B10G10R10_UNORM_PACK32}) {
        const VkPipeline pipeline = Pipeline(format, nullptr, nullptr, VK_NULL_HANDLE, tile_frag, cache);
        Target target(format, 64);
        const VkCommandBuffer commands = Commands(Pool());
        Begin(commands);
        Draw(commands, target, pipeline, nullptr, {{.25f, .5f, .75f, 1}});
        Submit(commands);
        const uint32_t expected = format == VK_FORMAT_R8G8B8A8_UNORM ? 0xffbf8040 : format == VK_FORMAT_R8G8B8A8_SRGB ? 0xffe1bc89 : 0xeff80100;
        const uint32_t got = *static_cast<uint32_t *>(mapped);
        bool near = true;
        if (format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) for (int c = 0; c < 3; ++c) near &= std::abs(int(got >> c * 10 & 1023) - int(expected >> c * 10 & 1023)) <= 1;
        else for (int c = 0; c < 4; ++c) near &= std::abs(int(got >> c * 8 & 255) - int(expected >> c * 8 & 255)) <= 1;
        printf("%d: %08x for %08x, ", format, got, expected);
        failed |= !near;
    }
    return failed;
}

int main(int argc, char **argv) {
    const char *library = argc > 1 ? argv[1] : "libvulkan.so";
    const std::pair<const char *, std::function<int()>> cases[]{
        {"tile image: no cache", [] { return TileImage(false); }},
        // Left to the shader cache layer (scripts/patches/fossilize-vexa-cache.patch), so never counted as a failure
        {"tile image: cached, known to be wrong", [] { printf("%s ", TileImage(true) ? "driver bug present," : "correct,"); return 0; }},
        {"view: another pool", [] { return Recycled([](auto, auto) { return Commands(Pool()); }); }},
        {"view: pool reset", [] { return Recycled([](auto pool, auto commands) { CHECK(vkResetCommandPool(device, pool, 0)); return commands; }); }},
        {"view: pool reset with release", [] { return Recycled([](auto pool, auto commands) {
            CHECK(vkResetCommandPool(device, pool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT)); return commands; }); }},
        {"view: pool reset before the view goes", [] { return Recycled([](auto pool, auto commands) { CHECK(vkResetCommandPool(device, pool, 0)); return commands; }, true); }},
        {"view: pool trimmed", [] { return Recycled([](auto pool, auto commands) { CHECK(vkResetCommandPool(device, pool, 0)); vkTrimCommandPool(device, pool, 0); return commands; }); }},
        {"view: buffer reset", [] { return Recycled([](auto, auto commands) { CHECK(vkResetCommandBuffer(commands, 0)); return commands; }); }},
        {"view: buffer reset with release", [] { return Recycled([](auto, auto commands) {
            CHECK(vkResetCommandBuffer(commands, VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT)); return commands; }); }},
        {"view: buffer begun again", [] { return Recycled([](auto, auto commands) { return commands; }); }},
        {"view: buffer freed", [] { return Recycled([](auto pool, auto commands) { vkFreeCommandBuffers(device, pool, 1, &commands); return Commands(pool); }); }},
        {"view: second buffer", [] { return Recycled([](auto pool, auto) { return Commands(pool); }); }},
        {"view: same format", [] { return Recycled([](auto, auto commands) { return commands; }, false, VK_FORMAT_R8G8B8A8_UNORM); }},
        {"view: classic render pass", [] { return RecycledFramebuffer(false); }},
        {"framebuffer: classic render pass", [] { return RecycledFramebuffer(true); }},
        {"geometry: block", [] { return Picture(&block_geom, nullptr); }},
        {"geometry: array of vectors", [] { return Picture(&array_geom, nullptr); }},
        {"geometry: array of vectors loaded at once", [] { return Picture(&whole_geom, nullptr); }},
        {"blend off: no factors, part of the mask", [] { return Blend(VK_BLEND_FACTOR_ZERO, 1); }},
        {"blend off: SRC1_COLOR, whole mask", [] { return Blend(VK_BLEND_FACTOR_SRC1_COLOR, 15); }},
        {"blend off: SRC1_COLOR, part of the mask", [] { return Blend(VK_BLEND_FACTOR_SRC1_COLOR, 1); }},
        {"blend off: ONE_MINUS_SRC1_ALPHA, part of the mask", [] { return Blend(VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA, 2); }},
        {"blend off: every leftover, dynamic rendering", [] { return BlendSweep(false); }},
        {"blend off: every leftover, render pass", [] { return BlendSweep(true); }},
        {"blend on: ZERO, part of the mask", [] { return Blend(VK_BLEND_FACTOR_ZERO, 7, VK_FORMAT_R8G8B8A8_UNORM, VK_TRUE); }},
    };
    int failed = 0;
    for (const auto &[name, run] : cases) {
        if (argc > 2 && std::strcmp(argv[2], name)) continue;
        printf("%-52s ", name);
        fflush(stdout);
        const pid_t child = fork();
        if (!child) {
            alarm(20);
            Start(library);
            const int result = run();
            fflush(stdout);
            _exit(result);
        }
        int status = 0;
        waitpid(child, &status, 0);
        if (WIFSIGNALED(status)) printf("CRASH, signal %d\n", WTERMSIG(status));
        else printf("%s\n", WEXITSTATUS(status) ? "FAIL" : "ok");
        failed += status != 0;
    }
    printf("%d failed\n", failed);
    return failed != 0;
}
