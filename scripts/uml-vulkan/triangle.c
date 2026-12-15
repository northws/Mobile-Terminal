/* Independent offscreen graphics regression. No Android or UML APIs.
 * A red triangle on blue exercises a render pass, draw, transfer and map. */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(call) do { VkResult result_ = (call); if (result_) { \
    fprintf(stderr, "%s failed (%d)\n", #call, result_); exit(1); } } while (0)
static VkDevice device;
static VkPhysicalDeviceMemoryProperties properties;
static VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    for (unsigned i=0; i<properties.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || (properties.memoryTypes[i].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize=req.size, .memoryTypeIndex=i};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(device, &info, NULL, &memory));
        return memory;
    }
    fputs("No suitable memory\n", stderr);
    exit(1);
}
#include "triangle.h"
int main(void) {
    VkInstanceCreateInfo ic = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic, NULL, &instance));
    uint32_t n=8;
    VkPhysicalDevice gpus[8];
    CHECK(vkEnumeratePhysicalDevices(instance, &n, gpus));
    if (!n) return 2;
    VkPhysicalDevice gpu=gpus[0];
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    printf("Graphics device %s (vendor %#x)\n", props.deviceName, props.vendorID);
    vkGetPhysicalDeviceMemoryProperties(gpu, &properties);
    VkQueueFamilyProperties families[32];
    n=32;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
    uint32_t family=0;
    while (family<n && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) family++;
    if (family==n) return 2;
    float priority=1;
    VkDeviceQueueCreateInfo qc = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family, .queueCount=1, .pQueuePriorities=&priority};
    VkDeviceCreateInfo dc = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1, .pQueueCreateInfos=&qc};
    CHECK(vkCreateDevice(gpu, &dc, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);
    enum { W=96, H=64 };
    VkImageCreateInfo image_info = {.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType=VK_IMAGE_TYPE_2D, .format=VK_FORMAT_R8G8B8A8_UNORM, .extent={W,H,1},
        .mipLevels=1, .arrayLayers=1, .samples=VK_SAMPLE_COUNT_1_BIT,
        .usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(device, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image, &req);
    VkDeviceMemory pixels=allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(device, image, pixels, 0));
    VkBufferCreateInfo bc = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=W*H*4, .usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(device, &bc, NULL, &buffer));
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkDeviceMemory staging=allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(device, buffer, staging, 0));
    struct triangle t;
    triangle_init(&t, device, 1, &image, image_info.format, W, H, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkCommandPoolCreateInfo pc = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool, .commandBufferCount=1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(device, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    triangle_draw(&t, cmd, 0);
    VkImageMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=image, .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, NULL, 0, NULL, 1, &barrier);
    VkBufferImageCopy copy = {.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}, .imageExtent={W,H,1}};
    vkCmdCopyImageToBuffer(cmd, image, barrier.newLayout, buffer, 1, &copy);
    VkMemoryBarrier host = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    void *map;
    CHECK(vkMapMemory(device, staging, 0, bc.size, 0, &map));
    uint32_t *rgba=map;
    uint32_t center=rgba[W*H/2+W/2], corner=rgba[0];
    printf("Offscreen RGBA8 center=%08x corner=%08x\n", center, corner);
    vkUnmapMemory(device, staging);
    vkDestroyCommandPool(device, pool, NULL);
    triangle_finish(&t, device);
    vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, staging, NULL);
    vkDestroyImage(device, image, NULL);
    vkFreeMemory(device, pixels, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    return !(center==0xff0000ff && corner==0xffff0000);
}
