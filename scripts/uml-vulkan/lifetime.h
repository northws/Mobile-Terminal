/* In a single loader connection, exceed the wire table size with each
 * pooled type. Run a real GPU submission after recycling these indices. */
static int exercise_pools(VkDevice d, uint32_t family, VkQueue q) {
    enum { batch = 256, loops = 260 };
    VkCommandPoolCreateInfo pc = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family};
    VkCommandBufferAllocateInfo ca = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandBufferCount=batch, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkCommandBuffer cmds[batch];
    VkDescriptorSetLayout layout, layouts[batch];
    VkDescriptorSetLayoutBinding binding = {.descriptorCount=1, .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .stageFlags=VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo lc = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1, .pBindings=&binding};
    CHECK(vkCreateDescriptorSetLayout(d, &lc, NULL, &layout));
    for (int i=0; i<batch; ++i) layouts[i] = layout;
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, batch};
    VkDescriptorPoolCreateInfo dc = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags=VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets=batch, .poolSizeCount=1, .pPoolSizes=&size};
    VkDescriptorSetAllocateInfo da = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorSetCount=batch, .pSetLayouts=layouts};
    VkDescriptorSet sets[batch];
    CHECK(vkCreateDescriptorPool(d, &dc, NULL, &da.descriptorPool));
    for (int i=0; i<loops; ++i) {
        CHECK(vkCreateCommandPool(d, &pc, NULL, &ca.commandPool));
        CHECK(vkAllocateCommandBuffers(d, &ca, cmds));
        CHECK(vkResetCommandPool(d, ca.commandPool, 0));
        VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmds[batch-1], &begin));
        CHECK(vkEndCommandBuffer(cmds[batch-1]));
        vkFreeCommandBuffers(d, ca.commandPool, batch/2, cmds);
        vkDestroyCommandPool(d, ca.commandPool, NULL);
        CHECK(vkAllocateDescriptorSets(d, &da, sets));
        CHECK(vkFreeDescriptorSets(d, da.descriptorPool, batch/2, sets));
        CHECK(vkResetDescriptorPool(d, da.descriptorPool, 0));
        VkQueue repeated;
        vkGetDeviceQueue(d, family, 0, &repeated);
        if (repeated != q) return 2;
    }
    vkDestroyDescriptorPool(d, da.descriptorPool, NULL);
    vkDestroyDescriptorSetLayout(d, layout, NULL);
    printf("lifetime: %u command buffers, %u sets, queue identity passed\n", batch*loops, batch*loops);
    return 0;
}

#define DEVICE_FUNC(fn) PFN_##fn fn = (PFN_##fn)vkGetDeviceProcAddr(d, #fn); if (!fn) return __LINE__
static int compare_requirements(VkMemoryRequirements2 a, VkMemoryRequirements2 b) {
    VkMemoryDedicatedRequirements *x = a.pNext, *y = b.pNext;
    return !a.memoryRequirements.size || a.memoryRequirements.size != b.memoryRequirements.size ||
        a.memoryRequirements.alignment != b.memoryRequirements.alignment ||
        a.memoryRequirements.memoryTypeBits != b.memoryRequirements.memoryTypeBits ||
        x->requiresDedicatedAllocation != y->requiresDedicatedAllocation ||
        x->prefersDedicatedAllocation != y->prefersDedicatedAllocation;
}
static int resources_test(VkInstance instance, VkPhysicalDevice gpu, VkDevice d, VkQueue queue) {
    DEVICE_FUNC(vkGetDeviceBufferMemoryRequirements);
    DEVICE_FUNC(vkGetDeviceImageMemoryRequirements);
    DEVICE_FUNC(vkGetDeviceImageSparseMemoryRequirements);
    DEVICE_FUNC(vkGetDeviceImageSubresourceLayout);
    DEVICE_FUNC(vkGetImageSubresourceLayout2);
    DEVICE_FUNC(vkCreatePrivateDataSlot);
    DEVICE_FUNC(vkDestroyPrivateDataSlot);
    DEVICE_FUNC(vkSetPrivateData);
    DEVICE_FUNC(vkGetPrivateData);
    PFN_vkGetPhysicalDeviceToolProperties tools = (PFN_vkGetPhysicalDeviceToolProperties)
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceToolProperties");
    if (!tools) return __LINE__;
    uint32_t count = 0;
    CHECK(tools(gpu, &count, NULL));
    if (count > 16) return __LINE__;
    VkPhysicalDeviceToolProperties props[17] = {0};
    for (int i=0; i<17; ++i) props[i].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TOOL_PROPERTIES;
    props[count].name[0] = 'x';
    uint32_t capacity = count+1;
    CHECK(tools(gpu, &capacity, props));
    if (count != capacity || props[count].name[0] != 'x') return __LINE__;
    printf("tools=%u\n", count);
    VkMemoryDedicatedRequirements x = {.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
        .requiresDedicatedAllocation=42, .prefersDedicatedAllocation=42}, y = x;
    VkMemoryRequirements2 a = {.sType=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext=&x}, b = a;
    b.pNext = &y;
    VkBufferCreateInfo bc = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=7777, .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VkDeviceBufferMemoryRequirements br = {.sType=VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS,.pCreateInfo=&bc};
    vkGetDeviceBufferMemoryRequirements(d, &br, &a);
    VkBuffer buf;
    CHECK(vkCreateBuffer(d, &bc, NULL, &buf));
    VkBufferMemoryRequirementsInfo2 bi = {.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,.buffer=buf};
    vkGetBufferMemoryRequirements2(d, &bi, &b);
    if (a.pNext != &x || b.pNext != &y || x.requiresDedicatedAllocation > 1 || compare_requirements(a,b)) return __LINE__;
    VkPrivateDataSlotCreateInfo pc = {.sType=VK_STRUCTURE_TYPE_PRIVATE_DATA_SLOT_CREATE_INFO};
    VkPrivateDataSlot slot[2];
    CHECK(vkCreatePrivateDataSlot(d, &pc, NULL, &slot[0]));
    CHECK(vkCreatePrivateDataSlot(d, &pc, NULL, &slot[1]));
    uint64_t value = 0;
    CHECK(vkSetPrivateData(d, VK_OBJECT_TYPE_QUEUE, (uintptr_t)queue, slot[0], 19));
    CHECK(vkSetPrivateData(d, VK_OBJECT_TYPE_BUFFER, (uintptr_t)buf, slot[0], UINT64_MAX));
    CHECK(vkSetPrivateData(d, VK_OBJECT_TYPE_BUFFER, (uintptr_t)buf, slot[1], 34));
    vkGetPrivateData(d, VK_OBJECT_TYPE_BUFFER, (uintptr_t)buf, slot[0], &value);
    if (value != UINT64_MAX) return __LINE__;
    vkDestroyPrivateDataSlot(d, slot[1], NULL);
    vkDestroyBuffer(d, buf, NULL);
    CHECK(vkCreateBuffer(d, &bc, NULL, &buf));
    vkGetPrivateData(d, VK_OBJECT_TYPE_BUFFER, (uintptr_t)buf, slot[0], &value);
    if (value) return __LINE__;
    vkGetPrivateData(d, VK_OBJECT_TYPE_QUEUE, (uintptr_t)queue, slot[0], &value);
    if (value != 19) return __LINE__;
    vkDestroyPrivateDataSlot(d, slot[0], NULL);
    vkDestroyBuffer(d, buf, NULL);
    puts("buffer requirements and private slot isolation passed");
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageFormatListCreateInfo list = {.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        .viewFormatCount=1, .pViewFormats=&format};
    VkImageCreateInfo ic = {.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext=&list, .imageType=VK_IMAGE_TYPE_2D,
        .extent={123,71,1}, .format=format, .samples=VK_SAMPLE_COUNT_1_BIT, .mipLevels=1,.arrayLayers=1,
        .tiling=VK_IMAGE_TILING_LINEAR, .usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkDeviceImageMemoryRequirements ir = {.sType=VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo=&ic};
    vkGetDeviceImageMemoryRequirements(d, &ir, &a);
    VkImageSubresource2 sub = {.sType=VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2, .imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT};
    VkDeviceImageSubresourceInfo info = {.sType=VK_STRUCTURE_TYPE_DEVICE_IMAGE_SUBRESOURCE_INFO,.pCreateInfo=&ic, .pSubresource=&sub};
    VkSubresourceLayout2 before = {.sType=VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2}, after = before;
    vkGetDeviceImageSubresourceLayout(d, &info, &before);
    uint32_t sparse = 1;
    VkSparseImageMemoryRequirements2 dummy = {.sType=VK_STRUCTURE_TYPE_SPARSE_IMAGE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageSparseMemoryRequirements(d, &ir, &sparse, &dummy);
    if (sparse) return __LINE__;
    VkImage image;
    CHECK(vkCreateImage(d, &ic, NULL, &image));
    VkImageMemoryRequirementsInfo2 ii = {.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image=image};
    vkGetImageMemoryRequirements2(d, &ii, &b);
    if (a.pNext != &x || b.pNext != &y || compare_requirements(a,b)) return __LINE__;
    vkGetImageSubresourceLayout2(d, image, &sub, &after);
    VkSubresourceLayout old;
    vkGetImageSubresourceLayout(d, image, &sub.imageSubresource, &old);
    vkDestroyImage(d, image, NULL);
    printf("linear image: size=%llu pitch=%llu/%llu/%llu\n", (unsigned long long)old.size,
        (unsigned long long)before.subresourceLayout.rowPitch, (unsigned long long)after.subresourceLayout.rowPitch,
        (unsigned long long)old.rowPitch);
    if (old.rowPitch < 123*4 || old.rowPitch != before.subresourceLayout.rowPitch || old.rowPitch != after.subresourceLayout.rowPitch ||
        old.offset != before.subresourceLayout.offset || old.offset != after.subresourceLayout.offset ||
        old.size != before.subresourceLayout.size || old.size != after.subresourceLayout.size) return __LINE__;
    return 0;
}
#include "test-copy.h"
#undef DEVICE_FUNC
