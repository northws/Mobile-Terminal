/* Ordinary Linux Vulkan application, linked only to libvulkan.so.1. */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#define COUNT 1024u
static const uint32_t kernel[] =
#include "dispatch.inc"
;

int main(void)
{
   uint32_t items[COUNT], initial[COUNT];
   if (getrandom(initial, sizeof(initial), 0) != sizeof(initial)) return 1;
   memcpy(items, initial, sizeof(items));
   int status = 1;
   VkInstance instance = VK_NULL_HANDLE;
   VkDevice device = VK_NULL_HANDLE;
   VkBuffer buffer = VK_NULL_HANDLE;
   VkDeviceMemory memory = VK_NULL_HANDLE;
   VkShaderModule shader = VK_NULL_HANDLE;
   VkPipeline pipeline = VK_NULL_HANDLE;
   VkPipelineLayout layout = VK_NULL_HANDLE;
   VkDescriptorSetLayout bindings = VK_NULL_HANDLE;
   VkDescriptorPool pool = VK_NULL_HANDLE;
   VkCommandPool commands = VK_NULL_HANDLE;
   VkFence fence = VK_NULL_HANDLE;
   void *map = NULL;
#define CHECK(call) do { VkResult result = (call); if (result != VK_SUCCESS) { fprintf(stderr, "%s failed (%d)\n", #call, result); goto done; } } while (0)
   VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
   VkInstanceCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
   CHECK(vkCreateInstance(&ic, NULL, &instance));
   uint32_t n = 0;
   VkPhysicalDevice devices[8], gpu = VK_NULL_HANDLE;
   CHECK(vkEnumeratePhysicalDevices(instance, &n, NULL));
   if (!n || n > 8) goto done;
   CHECK(vkEnumeratePhysicalDevices(instance, &n, devices));
   for (uint32_t i = 0; i < n; ++i) {
      VkPhysicalDeviceProperties props;
      vkGetPhysicalDeviceProperties(devices[i], &props);
      gpu = devices[i];
      printf("Vulkan %u.%u GPU %s (vendor %#x)\n", VK_VERSION_MAJOR(props.apiVersion),
             VK_VERSION_MINOR(props.apiVersion), props.deviceName, props.vendorID);
      break;
   }
   if (!gpu) goto done;
   VkPhysicalDeviceMaintenance3Properties limits = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
   VkPhysicalDeviceSubgroupProperties subgroup = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, .pNext = &limits};
   VkPhysicalDeviceIDProperties id = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, .pNext = &subgroup};
   VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &id};
   vkGetPhysicalDeviceProperties2(gpu, &props);
   if (!props.properties.vendorID || !subgroup.subgroupSize || props.pNext != &id || id.pNext != &subgroup ||
       subgroup.pNext != &limits || subgroup.sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES ||
       !limits.maxPerSetDescriptors || !limits.maxMemoryAllocationSize || limits.pNext) goto done;
   VkPhysicalDeviceVariablePointersFeatures pointers = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES,
      .variablePointers = UINT32_MAX, .variablePointersStorageBuffer = UINT32_MAX};
   VkPhysicalDevice16BitStorageFeatures storage = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
      .storageBuffer16BitAccess = UINT32_MAX, .pNext = &pointers};
   VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &storage};
   vkGetPhysicalDeviceFeatures2(gpu, &features);
   if (features.pNext != &storage || storage.pNext != &pointers || pointers.pNext || storage.storageBuffer16BitAccess > 1 ||
       pointers.variablePointersStorageBuffer > 1 || pointers.variablePointers > 1) goto done;
   features.features = (VkPhysicalDeviceFeatures){0};
   status = 2;
   VkQueueFamilyProperties families[32];
   n = 32;
   vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
   uint32_t family = 0;
   while (family < n && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
   if (family == n) goto done;
   float priority[2] = {1.0f, 0.5f};
   uint32_t queues = families[family].queueCount > 1 ? 2 : 1;
   VkDeviceQueueCreateInfo qc = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .queueFamilyIndex = family, .queueCount = queues, .pQueuePriorities = priority};
   const char *extensions[] = {VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
      VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, VK_KHR_BIND_MEMORY_2_EXTENSION_NAME,
      VK_KHR_MAINTENANCE_3_EXTENSION_NAME, VK_KHR_STORAGE_BUFFER_STORAGE_CLASS_EXTENSION_NAME,
      VK_KHR_16BIT_STORAGE_EXTENSION_NAME, VK_KHR_VARIABLE_POINTERS_EXTENSION_NAME};
   VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = &features, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc,
      .enabledExtensionCount = sizeof(extensions)/sizeof(*extensions), .ppEnabledExtensionNames = extensions};
   CHECK(vkCreateDevice(gpu, &dc, NULL, &device));
   VkQueue queue;
   vkGetDeviceQueue(device, family, queues-1, &queue);
   if (queues == 2) {
      VkQueue first;
      vkGetDeviceQueue(device, family, 0, &first);
      if (!first || !queue || first == queue) goto done;
      CHECK(vkQueueSubmit(first, 0, NULL, VK_NULL_HANDLE));
   }
   status = 3;
   VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = sizeof(items), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
   CHECK(vkCreateBuffer(device, &bc, NULL, &buffer));
   VkMemoryRequirements req;
   VkPhysicalDeviceMemoryProperties mem;
   vkGetBufferMemoryRequirements(device, buffer, &req);
   VkBufferMemoryRequirementsInfo2 info = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = buffer};
   VkMemoryDedicatedRequirements dedicate = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
      .requiresDedicatedAllocation = UINT32_MAX};
   VkMemoryRequirements2 req2 = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dedicate};
   PFN_vkGetBufferMemoryRequirements2KHR get = (PFN_vkGetBufferMemoryRequirements2KHR)
      vkGetDeviceProcAddr(device, "vkGetBufferMemoryRequirements2KHR");
   PFN_vkBindBufferMemory2KHR bind = (PFN_vkBindBufferMemory2KHR)vkGetDeviceProcAddr(device, "vkBindBufferMemory2KHR");
   if (!get || !bind) goto done;
   get(device, &info, &req2);
   if (req2.pNext != &dedicate || dedicate.requiresDedicatedAllocation > 1 || req.size != req2.memoryRequirements.size ||
       req.memoryTypeBits != req2.memoryRequirements.memoryTypeBits) goto done;
   vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
   uint32_t flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
   uint32_t t = 0;
   for (; t < mem.memoryTypeCount; ++t)
      if ((req.memoryTypeBits & (1u << t)) && (mem.memoryTypes[t].propertyFlags & flags) == flags) break;
   if (t == mem.memoryTypeCount) goto done;
   VkMemoryDedicatedAllocateInfo dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .buffer = buffer};
   VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &dedicated,
      .allocationSize = req.size, .memoryTypeIndex = t};
   CHECK(vkAllocateMemory(device, &alloc, NULL, &memory));
   VkBindBufferMemoryInfo binding2 = {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffer, .memory = memory};
   CHECK(bind(device, 1, &binding2));
   printf("Instance 1.1 subgroup=%u queues=%u dedicated=ok\n", subgroup.subgroupSize, queues);
   CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &map));
   memcpy(map, items, sizeof(items));
   status = 4;
   VkDescriptorSetLayoutBinding binding = {.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
   VkDescriptorSetLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 1, .pBindings = &binding};
   PFN_vkGetDescriptorSetLayoutSupportKHR support = (PFN_vkGetDescriptorSetLayoutSupportKHR)
      vkGetDeviceProcAddr(device, "vkGetDescriptorSetLayoutSupportKHR");
   if (!support) goto done;
   VkDescriptorSetLayoutSupport layoutSupport = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
   support(device, &lc, &layoutSupport);
   if (layoutSupport.supported != VK_TRUE || layoutSupport.sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT ||
       layoutSupport.pNext) goto done;
   printf("maintenance3=ok storage16=%u variablePointers=%u\n", storage.storageBuffer16BitAccess, pointers.variablePointers);
   CHECK(vkCreateDescriptorSetLayout(device, &lc, NULL, &bindings));
   VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
   VkDescriptorPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size};
   CHECK(vkCreateDescriptorPool(device, &pc, NULL, &pool));
   VkDescriptorSetAllocateInfo sa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &bindings};
   VkDescriptorSet set;
   CHECK(vkAllocateDescriptorSets(device, &sa, &set));
   VkDescriptorBufferInfo bi = {buffer, 0, sizeof(items)};
   VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .dstSet = set, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .pBufferInfo = &bi};
   vkUpdateDescriptorSets(device, 1, &write, 0, NULL);
   VkShaderModuleCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = sizeof(kernel), .pCode = kernel};
   CHECK(vkCreateShaderModule(device, &sc, NULL, &shader));
   VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = 1, .pSetLayouts = &bindings};
   CHECK(vkCreatePipelineLayout(device, &pl, NULL, &layout));
   VkComputePipelineCreateInfo cp = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .layout = layout, .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
      .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader, .pName = "main"}};
   CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, NULL, &pipeline));
   status = 5;
   VkCommandPoolCreateInfo cc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .queueFamilyIndex = family};
   CHECK(vkCreateCommandPool(device, &cc, NULL, &commands));
   VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .commandPool = commands, .commandBufferCount = 1};
   VkCommandBuffer cmd;
   CHECK(vkAllocateCommandBuffers(device, &ca, &cmd));
   VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
   CHECK(vkBeginCommandBuffer(cmd, &begin));
   vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
   vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
   vkCmdDispatch(cmd, COUNT / 64, 1, 1);
   VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
      .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
   vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                        0, 1, &barrier, 0, NULL, 0, NULL);
   CHECK(vkEndCommandBuffer(cmd));
   VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   CHECK(vkCreateFence(device, &fc, NULL, &fence));
   VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .commandBufferCount = 1, .pCommandBuffers = &cmd};
   CHECK(vkQueueSubmit(queue, 1, &submit, fence));
   // On timeout, let the one-shot child exit without destroying objects still in use.
   if (vkWaitForFences(device, 1, &fence, VK_TRUE, 5000000000ULL) != VK_SUCCESS) return 6;
   memcpy(items, map, sizeof(items));
   for (uint32_t i = 0; i < COUNT; ++i)
      if (items[i] != (initial[i] ^ 0x31415926u) + i*i) {
         fprintf(stderr, "SPIR-V mismatch at %u\n", i);
         goto done;
      }
   printf("Guest SPIR-V: %u results verified.\n", COUNT);
   status = 0;
done:
   if (device) {
      vkDestroyFence(device, fence, NULL);
      vkDestroyCommandPool(device, commands, NULL);
      vkDestroyPipeline(device, pipeline, NULL);
      vkDestroyPipelineLayout(device, layout, NULL);
      vkDestroyShaderModule(device, shader, NULL);
      vkDestroyDescriptorPool(device, pool, NULL);
      vkDestroyDescriptorSetLayout(device, bindings, NULL);
      if (map) vkUnmapMemory(device, memory);
      vkDestroyBuffer(device, buffer, NULL);
      vkFreeMemory(device, memory, NULL);
      vkDestroyDevice(device, NULL);
   }
   if (instance) vkDestroyInstance(instance, NULL);
#undef CHECK
   return status;
}
