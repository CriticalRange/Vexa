#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(call) do { VkResult r = (call); printf("%s=%d\n", #call, r); fflush(stdout); if (r != VK_SUCCESS) return 1; } while (0)

int main(void) {
  uint32_t count = 0;
  CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
  VkExtensionProperties *extensions = calloc(count, sizeof(*extensions));
  CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, extensions));
  int surface = 0;
  for (uint32_t i = 0; i < count; i++) surface |= !strcmp(extensions[i].extensionName, "VK_KHR_surface");
  free(extensions);
  if (!surface) return 2;
  VkInstanceCreateInfo optional_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  VkInstance optional_instance;
  CHECK(vkCreateInstance(&optional_info, NULL, &optional_instance));
  if (optional_info.pApplicationInfo != NULL) return 12;
  vkDestroyInstance(optional_instance, NULL);
  puts("VULKAN_OPTIONAL_APPINFO_OK");
  VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
  VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
  VkInstance instance;
  CHECK(vkCreateInstance(&info, NULL, &instance));
  if (info.pApplicationInfo != &app) return 10;
  PFN_vkEnumeratePhysicalDevices enumerate = (PFN_vkEnumeratePhysicalDevices)vkGetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices");
  if (!enumerate) return 3;
  CHECK(enumerate(instance, &count, NULL));
  if (!count) return 4;
  VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
  CHECK(enumerate(instance, &count, devices));
  VkPhysicalDevice gpu = devices[0];
  free(devices);
  VkPhysicalDeviceProperties properties;
  vkGetPhysicalDeviceProperties(gpu, &properties);
  printf("GPU=%s API=%x pointer_bits=%zu\n", properties.deviceName, properties.apiVersion, sizeof(void*) * 8);
  uint32_t extension_count = 0;
  CHECK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &extension_count, NULL));
  VkExtensionProperties *device_extensions = calloc(extension_count, sizeof(*device_extensions));
  CHECK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &extension_count, device_extensions));
  for (uint32_t i = 0; i < extension_count; i++)
    if (strstr(device_extensions[i].extensionName, "external_memory")) puts(device_extensions[i].extensionName);
  free(device_extensions);
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, NULL);
  VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
  uint32_t family = 0;
  while (family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family++;
  free(families);
  if (family == count) return 5;
  float priority = 1;
  VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority};
  VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info};
  VkDevice device;
  CHECK(vkCreateDevice(gpu, &device_info, NULL, &device));
  if (device_info.pQueueCreateInfos != &queue_info || queue_info.pQueuePriorities != &priority) return 11;
  PFN_vkGetDeviceQueue get_queue = (PFN_vkGetDeviceQueue)vkGetDeviceProcAddr(device, "vkGetDeviceQueue");
  if (!get_queue) return 6;
  VkQueue queue;
  get_queue(device, family, 0, &queue);
  CHECK(vkQueueWaitIdle(queue));
  VkPhysicalDeviceMemoryProperties memory_properties;
  vkGetPhysicalDeviceMemoryProperties(gpu, &memory_properties);
  VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 65536,
    .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
  VkBuffer buffer;
  CHECK(vkCreateBuffer(device, &buffer_info, NULL, &buffer));
  VkMemoryRequirements requirements;
  vkGetBufferMemoryRequirements(device, buffer, &requirements);
  uint32_t memory_type = 0;
  while (memory_type < memory_properties.memoryTypeCount &&
         (!(memory_properties.memoryTypes[memory_type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
          !(requirements.memoryTypeBits & (1u << memory_type)))) memory_type++;
  if (memory_type == memory_properties.memoryTypeCount) return 7;
  VkMemoryAllocateInfo allocation_info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = memory_type};
  VkDeviceMemory memory;
  CHECK(vkAllocateMemory(device, &allocation_info, NULL, &memory));
  CHECK(vkBindBufferMemory(device, buffer, memory, 0));
  void *mapped = NULL;
  CHECK(vkMapMemory(device, memory, 0, 65536, 0, &mapped));
  printf("mapped=%p\n", mapped);
  fflush(stdout);
  memset(mapped, 0x5a, 65536);
  VkMappedMemoryRange range = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = memory, .size = VK_WHOLE_SIZE};
  CHECK(vkFlushMappedMemoryRanges(device, 1, &range));
  CHECK(vkInvalidateMappedMemoryRanges(device, 1, &range));
  if (((unsigned char*)mapped)[65535] != 0x5a) return 8;
  // Two pipelines exercise array stride plus nested size_t/pointer conversion.
  const uint32_t code[] = {0x07230203,0x10000,0,5,0,0x20011,1,0x3000e,0,1,0x5000f,5,3,0x6e69616d,0,0x60010,3,17,1,1,1,0x20013,1,0x30021,2,1,0x50036,1,3,0,2,0x200f8,4,0x100fd,0x10038};
  VkShaderModuleCreateInfo shader_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(code), .pCode = code};
  VkShaderModule shader;
  CHECK(vkCreateShaderModule(device, &shader_info, NULL, &shader));
  VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  VkPipelineLayout layout;
  CHECK(vkCreatePipelineLayout(device, &layout_info, NULL, &layout));
  uint32_t spec_value = 1;
  VkSpecializationMapEntry spec_entry = {.constantID = 999, .offset = 0, .size = sizeof(spec_value)};
  VkSpecializationInfo specialization = {.mapEntryCount = 1, .pMapEntries = &spec_entry, .dataSize = sizeof(spec_value), .pData = &spec_value};
  VkComputePipelineCreateInfo pipeline_info[2] = {0};
  for (unsigned i = 0; i < 2; ++i) {
    pipeline_info[i].sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeline_info[i].stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipeline_info[i].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info[i].stage.module = shader;
    pipeline_info[i].stage.pName = "main";
    pipeline_info[i].stage.pSpecializationInfo = &specialization;
    pipeline_info[i].layout = layout;
  }
  pipeline_info[1].stage.module = VK_NULL_HANDLE;
  pipeline_info[1].stage.pNext = &shader_info;
  VkPipeline pipelines[2];
  PFN_vkCreateComputePipelines create_compute = (PFN_vkCreateComputePipelines)vkGetDeviceProcAddr(device, "vkCreateComputePipelines");
  if (!create_compute) return 14;
  CHECK(create_compute(device, VK_NULL_HANDLE, 2, pipeline_info, NULL, pipelines));
  if (pipeline_info[1].stage.module != VK_NULL_HANDLE || pipeline_info[1].stage.pNext != &shader_info || pipeline_info[1].stage.pSpecializationInfo != &specialization) return 15;
  for (unsigned i = 0; i < 2; ++i) vkDestroyPipeline(device, pipelines[i], NULL);
  vkDestroyPipelineLayout(device, layout, NULL);
  vkDestroyShaderModule(device, shader, NULL);
  VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  VkSampler sampler;
  CHECK(vkCreateSampler(device, &sampler_info, NULL, &sampler));
  VkDescriptorSetLayoutBinding binding = {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 2, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
  VkDescriptorSetLayoutCreateInfo descriptor_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &binding};
  VkDescriptorSetLayout descriptor_layout;
  CHECK(vkCreateDescriptorSetLayout(device, &descriptor_layout_info, NULL, &descriptor_layout));
  VkDescriptorPoolSize pool_size = {.type = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 2};
  VkDescriptorPoolCreateInfo descriptor_pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &pool_size};
  VkDescriptorPool descriptor_pool;
  CHECK(vkCreateDescriptorPool(device, &descriptor_pool_info, NULL, &descriptor_pool));
  VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool, .descriptorSetCount = 1, .pSetLayouts = &descriptor_layout};
  VkDescriptorSet set;
  CHECK(vkAllocateDescriptorSets(device, &set_info, &set));
  VkDescriptorUpdateTemplateEntry template_entry = {.dstBinding = 0, .descriptorCount = 2, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .offset = 0, .stride = sizeof(VkDescriptorImageInfo)};
  VkDescriptorUpdateTemplateCreateInfo template_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO, .descriptorUpdateEntryCount = 1, .pDescriptorUpdateEntries = &template_entry, .templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, .descriptorSetLayout = descriptor_layout};
  VkDescriptorUpdateTemplate descriptor_template;
  CHECK(vkCreateDescriptorUpdateTemplate(device, &template_info, NULL, &descriptor_template));
  VkDescriptorImageInfo image_infos[2] = {{.sampler = sampler}, {.sampler = sampler}};
  vkUpdateDescriptorSetWithTemplate(device, set, descriptor_template, image_infos);
  puts("descriptor template: two i386 sampler records updated");
  VkWriteDescriptorSet sampler_write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
    .dstSet = set, .dstBinding = 0, .descriptorCount = 2,
    .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = image_infos};
  vkUpdateDescriptorSets(device, 1, &sampler_write, 0, NULL);
  if (sampler_write.pImageInfo != image_infos || image_infos[0].sampler != sampler || image_infos[1].sampler != sampler) return 19;
  puts("VULKAN_DESCRIPTOR_IMAGE_ARRAY_OK");
  vkDestroyDescriptorUpdateTemplate(device, descriptor_template, NULL);
  vkDestroyDescriptorPool(device, descriptor_pool, NULL);
  vkDestroyDescriptorSetLayout(device, descriptor_layout, NULL);
  vkDestroySampler(device, sampler, NULL);
  VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family};
  VkCommandPool pool;
  CHECK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
  VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 2};
  VkCommandBuffer commands[2];
  CHECK(vkAllocateCommandBuffers(device, &command_info, commands));
  VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  VkCommandBuffer secondary[2];
  command_info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
  CHECK(vkAllocateCommandBuffers(device, &command_info, secondary));
  VkCommandBufferInheritanceInfo inheritance = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
  VkCommandBufferBeginInfo secondary_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .pInheritanceInfo = &inheritance};
  for (unsigned i = 0; i < 2; ++i) {
    CHECK(vkBeginCommandBuffer(secondary[i], &secondary_begin));
    CHECK(vkEndCommandBuffer(secondary[i]));
  }
  CHECK(vkBeginCommandBuffer(commands[0], &begin));
  VkBufferMemoryBarrier barriers[2] = {
    {.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_HOST_WRITE_BIT,
     .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
     .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED, .buffer=buffer, .offset=0, .size=32768},
    {.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask=VK_ACCESS_HOST_WRITE_BIT,
     .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
     .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED, .buffer=buffer, .offset=32768, .size=32768}
  };
  vkCmdPipelineBarrier(commands[0], VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
      0, 0, NULL, 2, barriers, 0, NULL);
  if (barriers[1].buffer != buffer || barriers[1].offset != 32768) return 13;
  puts("VULKAN_BARRIER_ARRAY_OK");
  PFN_vkCmdExecuteCommands execute = (PFN_vkCmdExecuteCommands)vkGetDeviceProcAddr(device, "vkCmdExecuteCommands");
  if (!execute) return 16;
  execute(commands[0], 2, secondary);
  vkCmdFillBuffer(commands[0], buffer, 0, 32768, 0xdeadbeef);
  VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
  vkCmdPipelineBarrier(commands[0], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
  VkBufferCopy2 regions[2] = {
    {.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2, .srcOffset = 0, .dstOffset = 32768, .size = 16384},
    {.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2, .srcOffset = 16384, .dstOffset = 49152, .size = 16384},
  };
  VkCopyBufferInfo2 copy_info = {.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2, .srcBuffer = buffer, .dstBuffer = buffer, .regionCount = 2, .pRegions = regions};
  PFN_vkCmdCopyBuffer2 copy_buffer = (PFN_vkCmdCopyBuffer2)vkGetDeviceProcAddr(device, "vkCmdCopyBuffer2");
  if (!copy_buffer) return 12;
  copy_buffer(commands[0], &copy_info);
  if (copy_info.pRegions != regions) return 13;
  CHECK(vkEndCommandBuffer(commands[0]));
  VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = commands};
  CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
  CHECK(vkQueueWaitIdle(queue));
  CHECK(vkInvalidateMappedMemoryRanges(device, 1, &range));
  printf("GPU readback=%08x,%08x\n", ((uint32_t*)mapped)[0], ((uint32_t*)mapped)[16383]);
  fflush(stdout);
  if (((uint32_t*)mapped)[0] != 0xdeadbeef || ((uint32_t*)mapped)[16383] != 0xdeadbeef) return 9;
  vkFreeCommandBuffers(device, pool, 2, commands);
  vkFreeCommandBuffers(device, pool, 2, secondary);
  vkDestroyCommandPool(device, pool, NULL);
  vkUnmapMemory(device, memory);
  vkDestroyBuffer(device, buffer, NULL);
  vkFreeMemory(device, memory, NULL);
  vkDestroyDevice(device, NULL);
  vkDestroyInstance(instance, NULL);
  puts("VULKAN_I386_BRIDGE_OK");
  return 0;
}
