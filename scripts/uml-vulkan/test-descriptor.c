/* Host regression for the sequence reported by CTS on Adreno/Turnip.
 * Querying a large layout without immutable samplers must leave the stream
 * usable. No large descriptor set or array is actually allocated here. */
#include <vulkan/vulkan.h>
#include <stdio.h>

int main(void) {
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion=VK_API_VERSION_1_4};
    VkInstanceCreateInfo ic = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo=&app};
    VkInstance instance;
    if (vkCreateInstance(&ic, NULL, &instance)) return 1;
    uint32_t n = 1;
    VkPhysicalDevice gpu;
    int status = 1;
    if (vkEnumeratePhysicalDevices(instance, &n, &gpu) || n != 1) goto cleanup;
    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueCount=1, .pQueuePriorities=&priority};
    VkDeviceCreateInfo dc = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1, .pQueueCreateInfos=&queue};
    VkDevice device;
    if (vkCreateDevice(gpu, &dc, NULL, &device)) goto cleanup;
    VkDescriptorSetLayoutBinding binding = {.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER,
        .descriptorCount=8388608, .stageFlags=VK_SHADER_STAGE_ALL};
    VkDescriptorSetLayoutCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1, .pBindings=&binding};
    VkDescriptorSetLayoutSupport support = {.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT,
        .supported=UINT32_MAX};
    vkGetDescriptorSetLayoutSupport(device, &ci, &support);
    /* Lavapipe and Turnip have different limits. Both true and false are valid. */
    if (support.supported > VK_TRUE) goto destroy;
    VkFormatProperties3 extended = {.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
    VkFormatProperties2 props = {.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext=&extended};
    vkGetPhysicalDeviceFormatProperties2(gpu, VK_FORMAT_R4G4_UNORM_PACK8, &props);
    if (props.formatProperties.optimalTilingFeatures != (uint32_t)extended.optimalTilingFeatures) goto destroy;
    extended.optimalTilingFeatures = 0;
    vkGetPhysicalDeviceFormatProperties2(gpu, VK_FORMAT_R8G8B8A8_UNORM, &props);
    if (!(extended.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT)) goto destroy;
    puts("Vulkan 8388608 descriptors without immutable samplers and subsequent format queries passed.");
    status = 0;
destroy:
    vkDestroyDevice(device, NULL);
cleanup:
    vkDestroyInstance(instance, NULL);
    return status;
}
