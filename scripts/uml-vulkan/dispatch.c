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

static const uint32_t address_kernel[] =
#include "address.inc"
;
int main(void)
{
   int modern = getenv("UML_VK_API") && !strcmp(getenv("UML_VK_API"), "1.4");
   int pushMode = modern && getenv("UML_VK_PUSH") ? atoi(getenv("UML_VK_PUSH")) : 0;
   int by_address = modern && getenv("UML_VK_ADDRESS");
   VkDeviceAddress address = 0;
   uint32_t maskValue = 0x31415926u;
   VkSemaphore timeline = VK_NULL_HANDLE;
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
   VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = modern ? VK_API_VERSION_1_4 : VK_API_VERSION_1_1};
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
   if (props.properties.apiVersion < app.apiVersion) return 77;
   VkPhysicalDeviceVulkan14Features v14 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES};
   VkPhysicalDeviceVulkan13Features v13 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .pNext=&v14};
   VkPhysicalDeviceVulkan12Features v12 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext=&v13};
   if (modern) {
      VkPhysicalDeviceVulkan14Properties p14 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_PROPERTIES};
      VkPhysicalDeviceVulkan13Properties p13 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES, .pNext=&p14};
      VkPhysicalDeviceVulkan12Properties p12 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES, .pNext=&p13};
      props.pNext = &p12;
      vkGetPhysicalDeviceProperties2(gpu, &props);
      VkPhysicalDeviceFeatures2 f = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext=&v12};
      vkGetPhysicalDeviceFeatures2(gpu, &f);
      VkPhysicalDeviceDescriptorIndexingFeatures indexing = {
         .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
      VkPhysicalDeviceDescriptorIndexingProperties limits12 = {
         .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
      f.pNext = &indexing;
      props.pNext = &limits12;
      vkGetPhysicalDeviceFeatures2(gpu, &f);
      vkGetPhysicalDeviceProperties2(gpu, &props);
      if (indexing.runtimeDescriptorArray != v12.runtimeDescriptorArray ||
          indexing.descriptorBindingVariableDescriptorCount != v12.descriptorBindingVariableDescriptorCount ||
          limits12.maxUpdateAfterBindDescriptorsInAllPools != p12.maxUpdateAfterBindDescriptorsInAllPools) goto done;
      printf("driver=%s timeline=%u sync2=%u maintenance6=%u pushLimit=%u\n", p12.driverName,
             v12.timelineSemaphore, v13.synchronization2, v14.maintenance6, p14.maxPushDescriptors);
      if (p12.pNext != &p13 || p13.pNext != &p14 || !p12.driverName[0] || !p13.maxSubgroupSize ||
          !v12.timelineSemaphore || !v13.synchronization2 || !v14.maintenance6) goto done;
   }
   VkExtensionProperties available[64];
   n = 64;
   CHECK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &n, available));
   int lists = 0, provoking = 0;
   for (uint32_t i = 0; i < n; ++i) {
      lists |= !strcmp(available[i].extensionName, VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
      provoking |= !strcmp(available[i].extensionName, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
   }
   VkPhysicalDeviceProvokingVertexFeaturesEXT pv = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
   VkPhysicalDeviceMultiviewFeatures views = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES,
      .pNext = provoking ? &pv : NULL};
   VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES, .pNext = &views};
   VkPhysicalDeviceShaderDrawParametersFeatures draw = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES, .pNext = &ycbcr};
   VkPhysicalDeviceVariablePointersFeatures pointers = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES, .pNext = &draw,
      .variablePointers = UINT32_MAX, .variablePointersStorageBuffer = UINT32_MAX};
   VkPhysicalDevice16BitStorageFeatures storage = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
      .storageBuffer16BitAccess = UINT32_MAX, .pNext = &pointers};
   VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &storage};
   vkGetPhysicalDeviceFeatures2(gpu, &features);
   if (features.pNext != &storage || storage.pNext != &pointers || pointers.pNext != &draw || draw.pNext != &ycbcr || !draw.shaderDrawParameters || storage.storageBuffer16BitAccess > 1 ||
       pointers.variablePointersStorageBuffer > 1 || pointers.variablePointers > 1) goto done;
   features.features = (VkPhysicalDeviceFeatures){0};
   if (modern) { v14.pNext = features.pNext; features.pNext = &v12; }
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
   const char *extensions[9] = {VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
      VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, VK_KHR_BIND_MEMORY_2_EXTENSION_NAME,
      VK_KHR_MAINTENANCE_3_EXTENSION_NAME, VK_KHR_STORAGE_BUFFER_STORAGE_CLASS_EXTENSION_NAME,
      VK_KHR_16BIT_STORAGE_EXTENSION_NAME, VK_KHR_VARIABLE_POINTERS_EXTENSION_NAME};
   uint32_t extension_count = 7;
   if (lists) extensions[extension_count++] = VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME;
   if (provoking) extensions[extension_count++] = VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME;
   VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = &features, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc,
      .enabledExtensionCount = extension_count, .ppEnabledExtensionNames = extensions};
   if (modern) {
      if (by_address && !v12.bufferDeviceAddress) { puts("hardware device addresses unavailable"); return 77; }
      if (!by_address) v12.bufferDeviceAddress = v12.bufferDeviceAddressCaptureReplay = VK_FALSE;
      // Multi-device addresses are never valid in this one-GPU profile.
      v12.bufferDeviceAddressMultiDevice = VK_TRUE;
      if (vkCreateDevice(gpu, &dc, NULL, &device) != VK_ERROR_FEATURE_NOT_PRESENT) goto done;
      v12.bufferDeviceAddressMultiDevice = VK_FALSE;
   }
   CHECK(vkCreateDevice(gpu, &dc, NULL, &device));
#define LOAD(name) PFN_##name call_##name = (PFN_##name)vkGetDeviceProcAddr(device, #name); \
   if (modern && !call_##name) { fprintf(stderr, "Missing %s\n", #name); goto done; }
   LOAD(vkCmdPushDescriptorSetWithTemplate);
   LOAD(vkCmdPushDescriptorSetWithTemplate2);
   LOAD(vkMapMemory2);
   LOAD(vkUnmapMemory2);
   LOAD(vkCmdBindDescriptorSets2);
   LOAD(vkCmdPushConstants2);
   LOAD(vkCmdPipelineBarrier2);
   LOAD(vkQueueSubmit2);
   LOAD(vkWaitSemaphores);
   LOAD(vkGetSemaphoreCounterValue);
   if (lists) {
      VkFormat formats[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
      VkImageFormatListCreateInfo list = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
         .viewFormatCount = 2, .pViewFormats = formats};
      VkPhysicalDeviceImageFormatInfo2 fi = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
         .pNext = &list, .type = VK_IMAGE_TYPE_2D, .format = formats[0], .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
         .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT};
      VkImageFormatProperties2 fp = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
      CHECK(vkGetPhysicalDeviceImageFormatProperties2(gpu, &fi, &fp));
      if (!fp.imageFormatProperties.maxExtent.width) goto done;
      VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &list,
         .imageType = fi.type, .format = fi.format, .usage = fi.usage, .flags = fi.flags,
         .extent = {32, 32, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT};
      VkImage image;
      CHECK(vkCreateImage(device, &ic, NULL, &image));
      vkDestroyImage(device, image, NULL);
   }
   if (views.multiview) {
      uint32_t mask = 3;
      VkRenderPassMultiviewCreateInfo mv = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO,
         .subpassCount = 1, .pViewMasks = &mask, .correlationMaskCount = 1, .pCorrelationMasks = &mask};
      VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS};
      VkRenderPassCreateInfo rp = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .pNext = &mv,
         .subpassCount = 1, .pSubpasses = &sub};
      VkRenderPass pass;
      CHECK(vkCreateRenderPass(device, &rp, NULL, &pass));
      vkDestroyRenderPass(device, pass, NULL);
   }
   printf("imageFormats=%d provokingLast=%u multiview=%u\n", lists, pv.provokingVertexLast, views.multiview);
   VkQueue queue;
   VkDeviceQueueInfo2 qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2, .queueFamilyIndex = family, .queueIndex = queues-1};
   vkGetDeviceQueue2(device, &qi, &queue);
   if (!queue) goto done;
   if (ycbcr.samplerYcbcrConversion) {
      VkFormatProperties fp;
      VkFormat format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
      vkGetPhysicalDeviceFormatProperties(gpu, format, &fp);
      if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT) {
         VkSamplerYcbcrConversionCreateInfo yc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,
            .format = format, .ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601,
            .ycbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_NARROW};
         VkSamplerYcbcrConversion conv;
         CHECK(vkCreateSamplerYcbcrConversion(device, &yc, NULL, &conv));
         VkSamplerYcbcrConversionInfo link = {.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO, .conversion = conv};
         VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .pNext = &link,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
         VkSampler sampler;
         CHECK(vkCreateSampler(device, &si, NULL, &sampler));
         vkDestroySampler(device, sampler, NULL);
         vkDestroySamplerYcbcrConversion(device, conv, NULL);
         puts("YCbCr sampler verified");
      }
   }
   if (queues == 2) {
      VkQueue first;
      vkGetDeviceQueue(device, family, 0, &first);
      if (!first || !queue || first == queue) goto done;
      CHECK(vkQueueSubmit(first, 0, NULL, VK_NULL_HANDLE));
   }
   status = 3;
   VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = sizeof(items), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
   if (by_address) bc.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
   if (v12.bufferDeviceAddressCaptureReplay) bc.flags |= VK_BUFFER_CREATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT;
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
   VkMemoryAllocateFlagsInfo mask = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
      .flags = VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT, .deviceMask = 1, .pNext = &dedicated};
   VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &mask,
      .allocationSize = req.size, .memoryTypeIndex = t};
   if (by_address) mask.flags |= VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
   if (v12.bufferDeviceAddressCaptureReplay) mask.flags |= VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT;
   CHECK(vkAllocateMemory(device, &alloc, NULL, &memory));
   VkBindBufferMemoryInfo binding2 = {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffer, .memory = memory};
   CHECK(bind(device, 1, &binding2));
   if (by_address) {
      LOAD(vkGetBufferDeviceAddress);
      VkBufferDeviceAddressInfo ai = {.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer=buffer};
      address = call_vkGetBufferDeviceAddress(device, &ai);
      if (!address || address != call_vkGetBufferDeviceAddress(device, &ai)) goto done;
      if (v12.bufferDeviceAddressCaptureReplay) {
         LOAD(vkGetBufferOpaqueCaptureAddress);
         LOAD(vkGetDeviceMemoryOpaqueCaptureAddress);
         VkDeviceMemoryOpaqueCaptureAddressInfo mi = {.sType=VK_STRUCTURE_TYPE_DEVICE_MEMORY_OPAQUE_CAPTURE_ADDRESS_INFO,.memory=memory};
         uint64_t a = call_vkGetBufferOpaqueCaptureAddress(device, &ai);
         uint64_t m = call_vkGetDeviceMemoryOpaqueCaptureAddress(device, &mi);
         if (a != call_vkGetBufferOpaqueCaptureAddress(device, &ai) || m != call_vkGetDeviceMemoryOpaqueCaptureAddress(device, &mi)) goto done;
         printf("stable capture queries buffer=%d memory=%d\n", !!a, !!m);
      }
   }
#undef LOAD
   printf("Instance 1.%u subgroup=%u queues=%u dedicated=ok\n", VK_VERSION_MINOR(app.apiVersion), subgroup.subgroupSize, queues);
   if (modern) {
      VkMemoryMapInfo mi = {.sType=VK_STRUCTURE_TYPE_MEMORY_MAP_INFO, .memory=memory, .size=VK_WHOLE_SIZE};
      CHECK(call_vkMapMemory2(device, &mi, &map));
   } else CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &map));
   memcpy(map, items, sizeof(items));
   status = 4;
   VkDescriptorSetLayoutBinding binding = {.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
   VkDescriptorBindingFlags bindingFlags = !pushMode && v12.descriptorBindingVariableDescriptorCount ?
      VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT : 0;
   VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {
      .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
      .bindingCount=1, .pBindingFlags=&bindingFlags};
   if (bindingFlags) binding.descriptorCount = 4;
   VkDescriptorSetLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = 1, .pBindings = &binding};
   PFN_vkGetDescriptorSetLayoutSupportKHR support = (PFN_vkGetDescriptorSetLayoutSupportKHR)
      vkGetDeviceProcAddr(device, "vkGetDescriptorSetLayoutSupportKHR");
   if (!support) goto done;
   VkDescriptorSetLayoutSupport layoutSupport = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
   VkDescriptorSetVariableDescriptorCountLayoutSupport variable = {
      .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_LAYOUT_SUPPORT};
   if (pushMode) {
      if (!v14.pushDescriptor) goto done;
      lc.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT;
   }
   if (bindingFlags) { lc.pNext = &flagsInfo; layoutSupport.pNext = &variable; }
   support(device, &lc, &layoutSupport);
   if (bindingFlags && (variable.maxVariableDescriptorCount < 4 || layoutSupport.pNext != &variable)) goto done;
   printf("descriptorIndexing=%u variableCount=%u layoutLimit=%u\n", v12.descriptorIndexing,
          !!bindingFlags, variable.maxVariableDescriptorCount);
   if (layoutSupport.supported != VK_TRUE || layoutSupport.sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT ||
       (!bindingFlags && layoutSupport.pNext)) goto done;
   printf("maintenance3=ok storage16=%u variablePointers=%u\n", storage.storageBuffer16BitAccess, pointers.variablePointers);
   CHECK(vkCreateDescriptorSetLayout(device, &lc, NULL, &bindings));
   VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
   VkDescriptorPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size};
   CHECK(vkCreateDescriptorPool(device, &pc, NULL, &pool));
   VkDescriptorSetAllocateInfo sa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &bindings};
   uint32_t actual = 1;
   VkDescriptorSetVariableDescriptorCountAllocateInfo counts = {
      .sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
      .descriptorSetCount=1, .pDescriptorCounts=&actual};
   if (bindingFlags) sa.pNext = &counts;
   VkDescriptorSet set;
   if (!pushMode) CHECK(vkAllocateDescriptorSets(device, &sa, &set));
   VkDescriptorBufferInfo bi = {buffer, 0, sizeof(items)};
   VkDescriptorUpdateTemplateEntry entry = {.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .offset = 8, .stride = sizeof(bi)};
   VkDescriptorUpdateTemplateCreateInfo tc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO,
      .descriptorUpdateEntryCount = 1, .pDescriptorUpdateEntries = &entry, .descriptorSetLayout = bindings};
   VkDescriptorUpdateTemplate update;
   struct { uint64_t padding; VkDescriptorBufferInfo data; } payload = {0, bi};
   VkShaderModuleCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = sizeof(kernel), .pCode = kernel};
   if (by_address) { sc.codeSize = sizeof(address_kernel); sc.pCode = address_kernel; }
   CHECK(vkCreateShaderModule(device, &sc, NULL, &shader));
   VkPushConstantRange range = {.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT, .size=by_address ? 8 : 4};
   VkPipelineLayoutCreateInfo pl = {.pushConstantRangeCount=1, .pPushConstantRanges=&range, .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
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
   if (pushMode) {
      tc.templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS;
      tc.pipelineBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
      tc.pipelineLayout = layout;
   }
   CHECK(vkCreateDescriptorUpdateTemplate(device, &tc, NULL, &update));
   if (pushMode == 1) call_vkCmdPushDescriptorSetWithTemplate(cmd, update, layout, 0, &payload);
   else if (pushMode == 2) {
      VkPushDescriptorSetWithTemplateInfo info = {.sType=VK_STRUCTURE_TYPE_PUSH_DESCRIPTOR_SET_WITH_TEMPLATE_INFO,
         .descriptorUpdateTemplate=update, .layout=layout, .pData=&payload};
      call_vkCmdPushDescriptorSetWithTemplate2(cmd, &info);
   } else vkUpdateDescriptorSetWithTemplate(device, set, update, &payload);
   vkDestroyDescriptorUpdateTemplate(device, update, NULL);
   if (modern) {
      VkBindDescriptorSetsInfo db = {.sType=VK_STRUCTURE_TYPE_BIND_DESCRIPTOR_SETS_INFO,
         .stageFlags=VK_SHADER_STAGE_COMPUTE_BIT, .layout=layout, .descriptorSetCount=1, .pDescriptorSets=&set};
      VkPushConstantsInfo push = {.sType=VK_STRUCTURE_TYPE_PUSH_CONSTANTS_INFO,
         .stageFlags=VK_SHADER_STAGE_COMPUTE_BIT, .layout=layout, .size=4, .pValues=&maskValue};
      if (!pushMode) call_vkCmdBindDescriptorSets2(cmd, &db);
      if (by_address) { push.size = sizeof(address); push.pValues = &address; }
      call_vkCmdPushConstants2(cmd, &push);
   } else {
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
      vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &maskValue);
   }
   vkCmdSetDeviceMask(cmd, 1);
   vkCmdDispatchBase(cmd, 0, 0, 0, COUNT / 64, 1, 1);
   VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
      .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
   if (modern) {
      VkMemoryBarrier2 b = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
         .srcStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .srcAccessMask=VK_ACCESS_2_SHADER_WRITE_BIT,
         .dstStageMask=VK_PIPELINE_STAGE_2_HOST_BIT, .dstAccessMask=VK_ACCESS_2_HOST_READ_BIT};
      VkDependencyInfo dep = {.sType=VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount=1, .pMemoryBarriers=&b};
      call_vkCmdPipelineBarrier2(cmd, &dep);
   } else vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                        0, 1, &barrier, 0, NULL, 0, NULL);
   CHECK(vkEndCommandBuffer(cmd));
   VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   CHECK(vkCreateFence(device, &fc, NULL, &fence));
   VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .commandBufferCount = 1, .pCommandBuffers = &cmd};
   if (modern) {
      VkSemaphoreTypeCreateInfo type = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
         .semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE, .initialValue=2};
      VkSemaphoreCreateInfo sem = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext=&type};
      CHECK(vkCreateSemaphore(device, &sem, NULL, &timeline));
      VkSemaphoreSubmitInfo signal = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
         .semaphore=timeline, .value=3, .stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
      VkCommandBufferSubmitInfo cb = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer=cmd};
      VkSubmitInfo2 job = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount=1, .pCommandBufferInfos=&cb,
         .signalSemaphoreInfoCount=1, .pSignalSemaphoreInfos=&signal};
      CHECK(call_vkQueueSubmit2(queue, 1, &job, fence));
      VkSemaphoreWaitInfo wait = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount=1,
         .pSemaphores=&timeline, .pValues=&signal.value};
      if (call_vkWaitSemaphores(device, &wait, 5000000000ULL) != VK_SUCCESS) return 6;
      uint64_t counter = 0;
      if (call_vkGetSemaphoreCounterValue(device, timeline, &counter) != VK_SUCCESS || counter != 3) return 6;
   } else CHECK(vkQueueSubmit(queue, 1, &submit, fence));
   // On timeout, let the one-shot child exit without destroying objects still in use.
   if (vkWaitForFences(device, 1, &fence, VK_TRUE, 5000000000ULL) != VK_SUCCESS) return 6;
   memcpy(items, map, sizeof(items));
   for (uint32_t i = 0; i < COUNT; ++i)
      if (items[i] != (initial[i] ^ 0x31415926u) + i*i) {
         fprintf(stderr, "SPIR-V mismatch at %u\n", i);
         goto done;
      }
   if (modern) {
      VkMemoryUnmapInfo u = {.sType=VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO, .memory=memory};
      CHECK(call_vkUnmapMemory2(device, &u));
      map = NULL;
      puts("map2, bind2, push2, barrier2, submit2, timeline=3, unmap2 verified");
   }
   if (by_address) puts("GPU address shader verified");
   if (pushMode) printf("push template %d verified\n", pushMode);
   printf("Guest SPIR-V: %u results verified.\n", COUNT);
   status = 0;
done:
   if (device) {
      if (timeline) vkDestroySemaphore(device, timeline, NULL);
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
