/* Direct MediaCodec AHardwareBuffer conversion on the Android Vulkan device.
 * The caller transfers ownership of acquire_fd and owns the returned sync fd. */
#ifndef UML_VIDEO_VULKAN_H
#define UML_VIDEO_VULKAN_H

#include <android/hardware_buffer.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <stdlib.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <dlfcn.h>

// Decoder and compositor rotate independent queues. Imports retain the
// existing gralloc storage. Allocate only on a miss, never preallocate AHBs.
#define VIDEO_VK_SLOTS 8u
#define VIDEO_VK_IMPORTS 16u
#define VIDEO_VK_WAIT_NS 3000000000ull
#define VIDEO_VK_FN(device, name) ((PFN_##name)vkGetDeviceProcAddr((device), #name))

struct video_vk_key {
    VkFormat format;
    uint64_t external_format;
    VkSamplerYcbcrModelConversion model;
    VkSamplerYcbcrRange range;
    VkComponentMapping components;
    VkChromaLocation x_chroma;
    VkChromaLocation y_chroma;
    VkBool32 ycbcr;
};

struct video_vk_image {
    uint64_t id;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet descriptor;
    VkFramebuffer framebuffer;
    uint64_t used;
};

struct video_vk_slot {
    struct video_vk_image *input, *output;
    VkCommandBuffer command;
    VkFence retire;
    VkSemaphore acquire;
    VkSemaphore release;
    bool pending;
    VkQueryPool timestamps;
};

struct video_vk_state {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID properties;
    PFN_vkImportSemaphoreFdKHR import_fd;
    PFN_vkGetSemaphoreFdKHR export_fd;
    VkQueue queue;
    uint32_t queue_family;
    VkCommandPool command_pool;
    VkRenderPass render_pass;
    VkDescriptorSetLayout descriptor_layout;
    VkDescriptorPool descriptor_pool;
    VkSamplerYcbcrConversion conversion;
    VkSampler sampler;
    VkPipelineLayout pipeline_layout;
    VkPipeline pipeline;
    VkPipelineCache pipeline_cache;
    struct video_vk_key key;
    bool key_valid;
    struct video_vk_slot slots[VIDEO_VK_SLOTS];
    struct video_vk_image inputs[VIDEO_VK_IMPORTS], outputs[VIDEO_VK_IMPORTS];
    uint32_t next_slot, hits_in, hits_out;
    float period;
    uint32_t timestamp_bits;
};

static struct video_vk_state video_vk;
static pthread_mutex_t video_vk_mutex = PTHREAD_MUTEX_INITIALIZER;

// All windows are bounded and protected by video_vk_mutex. Read GPU
// timestamps only when the existing retirement fence has completed.
struct video_vk_window { uint64_t samples[120]; unsigned n; };
static int video_vk_cmp(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}
static void video_vk_sample(struct video_vk_window *window, const char *name, uint64_t ns)
{
    window->samples[window->n++] = ns;
    if (window->n < 120) return;
    qsort(window->samples, 120, sizeof(uint64_t), video_vk_cmp);
    fprintf(stderr, "UML-DISPLAY p95_us n=120 %s=%llu\n", name,
            (unsigned long long)(window->samples[113] / 1000));
    window->n = 0;
}
static uint64_t video_vk_clock(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static bool video_vk_has_extension(const VkExtensionProperties *extensions,
                                   uint32_t count, const char *name)
{
    for (uint32_t i = 0; i < count; ++i)
        if (!strcmp(extensions[i].extensionName, name)) return true;
    return false;
}

static void video_vk_log(const char *where, VkResult result)
{
    static unsigned errors;
    if (++errors <= 4 || errors % 300 == 0)
        fprintf(stderr, "UML-DISPLAY video VK %s VkResult=%d\n", where, result);
}

static void video_vk_destroy_image(struct video_vk_image *image)
{
    if (video_vk.device) {
        if (image->view) vkDestroyImageView(video_vk.device, image->view, NULL);
        if (image->image) vkDestroyImage(video_vk.device, image->image, NULL);
        if (image->memory) vkFreeMemory(video_vk.device, image->memory, NULL);
    }
    memset(image, 0, sizeof(*image));
}

static void video_vk_wait_slot(struct video_vk_slot *slot)
{
    if (!slot->pending) return;
    VkResult r = vkWaitForFences(video_vk.device, 1, &slot->retire, VK_TRUE, VIDEO_VK_WAIT_NS);
    if (r != VK_SUCCESS) {
        /* Destruction must never race queued work, even after a timeout. */
        r = vkWaitForFences(video_vk.device, 1, &slot->retire, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS) video_vk_log("wait-retire", r);
    }
    if (r == VK_SUCCESS && slot->timestamps) {
        uint64_t ticks[2];
        if (vkGetQueryPoolResults(video_vk.device, slot->timestamps, 0, 2, sizeof(ticks), ticks,
                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            static struct video_vk_window gpu;
            uint64_t mask = UINT64_MAX >> (64 - video_vk.timestamp_bits);
            video_vk_sample(&gpu, "convert_gpu", (uint64_t)(((ticks[1] - ticks[0]) & mask)
                            * (double)video_vk.period));
        }
    }
    slot->pending = false;
}

static void video_vk_evict(struct video_vk_image *image)
{
    for (unsigned index = 0; index < VIDEO_VK_SLOTS; ++index) {
        struct video_vk_slot *slot = &video_vk.slots[index];
        if (slot->input == image || slot->output == image) {
            video_vk_wait_slot(slot);
            slot->input = slot->output = NULL;
        }
    }
    VkDescriptorSet descriptor = image->descriptor;
    if (image->framebuffer) vkDestroyFramebuffer(video_vk.device, image->framebuffer, NULL);
    video_vk_destroy_image(image);
    image->descriptor = descriptor;
}

static void video_vk_expire(uint64_t cutoff)
{
    for (unsigned index = 0; index < VIDEO_VK_IMPORTS; ++index) {
        if (video_vk.inputs[index].used <= cutoff) video_vk_evict(video_vk.inputs + index);
        if (video_vk.outputs[index].used <= cutoff) video_vk_evict(video_vk.outputs + index);
    }
}

static struct video_vk_image *video_vk_lookup(struct video_vk_image *entries, uint64_t id)
{
    struct video_vk_image *oldest = entries;
    for (unsigned index = 0; index < VIDEO_VK_IMPORTS; ++index) {
        if (id && entries[index].id == id) return entries + index;
        if (entries[index].used < oldest->used) oldest = entries + index;
    }
    return oldest;
}

// At most one sleeper per vtest worker. It never owns the driver context
// across sleep, and checks the current stream again under the submit lock.
static const VkPipelineStageFlags video_acquire_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
static uint64_t video_last_submit;
static bool video_reaper_running;
static void *video_vk_reap_idle(void *unused)
{
    (void)unused;
    for (;;) {
        const struct timespec delay = {.tv_sec = 2};
        nanosleep(&delay, NULL);
        pthread_mutex_lock(&video_vk_mutex);
        uint64_t now = video_vk_clock();
        if (video_vk.device && now >= 2000000000ull) video_vk_expire(now - 2000000000ull);
        if (now - video_last_submit >= 2000000000ull) {
#ifdef VIDEO_IDLE_CLOSE
            VIDEO_IDLE_CLOSE();
#endif
            video_reaper_running = false;
            pthread_mutex_unlock(&video_vk_mutex);
            return NULL;
        }
        pthread_mutex_unlock(&video_vk_mutex);
    }
}

static void video_note_submit(void)
{
    video_last_submit = video_vk_clock();
    if (!video_reaper_running) {
        pthread_t thread;
        if (!pthread_create(&thread, NULL, video_vk_reap_idle, NULL)) {
            pthread_detach(thread);
            video_reaper_running = true;
        }
    }
}

static void video_vk_destroy_cache(void)
{
    if (!video_vk.device) return;
    video_vk_expire(UINT64_MAX);
    if (video_vk.pipeline) vkDestroyPipeline(video_vk.device, video_vk.pipeline, NULL);
    if (video_vk.pipeline_layout) vkDestroyPipelineLayout(video_vk.device, video_vk.pipeline_layout, NULL);
    if (video_vk.descriptor_pool) vkDestroyDescriptorPool(video_vk.device, video_vk.descriptor_pool, NULL);
    if (video_vk.descriptor_layout) vkDestroyDescriptorSetLayout(video_vk.device, video_vk.descriptor_layout, NULL);
    if (video_vk.sampler) vkDestroySampler(video_vk.device, video_vk.sampler, NULL);
    if (video_vk.conversion) vkDestroySamplerYcbcrConversion(video_vk.device, video_vk.conversion, NULL);
    if (video_vk.render_pass) vkDestroyRenderPass(video_vk.device, video_vk.render_pass, NULL);
    if (video_vk.pipeline_cache) vkDestroyPipelineCache(video_vk.device, video_vk.pipeline_cache, NULL);
    video_vk.pipeline = VK_NULL_HANDLE;
    video_vk.pipeline_layout = VK_NULL_HANDLE;
    video_vk.descriptor_pool = VK_NULL_HANDLE;
    video_vk.descriptor_layout = VK_NULL_HANDLE;
    video_vk.sampler = VK_NULL_HANDLE;
    video_vk.conversion = VK_NULL_HANDLE;
    video_vk.render_pass = VK_NULL_HANDLE;
    video_vk.pipeline_cache = VK_NULL_HANDLE;
    video_vk.key_valid = false;
}

static void video_vk_shutdown_locked(void)
{
    if (!video_vk.instance) return;
    video_vk_destroy_cache();
    if (video_vk.device) {
        for (uint32_t i = 0; i < VIDEO_VK_SLOTS; ++i) {
            struct video_vk_slot *slot = &video_vk.slots[i];
            if (slot->timestamps) vkDestroyQueryPool(video_vk.device, slot->timestamps, NULL);
            if (slot->retire) vkDestroyFence(video_vk.device, slot->retire, NULL);
            if (slot->acquire) vkDestroySemaphore(video_vk.device, slot->acquire, NULL);
            if (slot->release) vkDestroySemaphore(video_vk.device, slot->release, NULL);
        }
        if (video_vk.command_pool) vkDestroyCommandPool(video_vk.device, video_vk.command_pool, NULL);
        vkDestroyDevice(video_vk.device, NULL);
    }
    vkDestroyInstance(video_vk.instance, NULL);
    memset(&video_vk, 0, sizeof(video_vk));
}

static void video_vk_shutdown(void) __attribute__((unused));
static void video_vk_shutdown(void)
{
    pthread_mutex_lock(&video_vk_mutex);
    video_vk_shutdown_locked();
#ifdef VIDEO_IDLE_CLOSE
    VIDEO_IDLE_CLOSE();
#endif
    pthread_mutex_unlock(&video_vk_mutex);
}

static VkResult video_vk_init(void)
{
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "Warp MediaCodec converter",
        .applicationVersion = 1,
        .pEngineName = "Warp",
        .engineVersion = 1,
        .apiVersion = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo instance_info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkResult r = vkCreateInstance(&instance_info, NULL, &video_vk.instance);
    if (r != VK_SUCCESS) return r;

    uint32_t physical_count = 0;
    r = vkEnumeratePhysicalDevices(video_vk.instance, &physical_count, NULL);
    if (r != VK_SUCCESS || physical_count == 0) return r == VK_SUCCESS ? VK_ERROR_INITIALIZATION_FAILED : r;
    VkPhysicalDevice physicals[16];
    if (physical_count > 16) physical_count = 16;
    r = vkEnumeratePhysicalDevices(video_vk.instance, &physical_count, physicals);
    if (r != VK_SUCCESS) return r;

    for (uint32_t p = 0; p < physical_count && !video_vk.device; ++p) {
        uint32_t ext_count = 0;
        if (vkEnumerateDeviceExtensionProperties(physicals[p], NULL, &ext_count, NULL) != VK_SUCCESS || !ext_count)
            continue;
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(physicals[p], &props);
        if (props.apiVersion < VK_API_VERSION_1_1) continue;
        VkExtensionProperties *exts = calloc(ext_count, sizeof(*exts));
        if (!exts) return VK_ERROR_OUT_OF_HOST_MEMORY;
        r = vkEnumerateDeviceExtensionProperties(physicals[p], NULL, &ext_count, exts);
        const char *required[] = {
            VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
            VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
            VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
        };
        bool has_required = r == VK_SUCCESS;
        for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i)
            has_required = has_required && video_vk_has_extension(exts, ext_count, required[i]);
        free(exts);
        if (!has_required) continue;

        uint32_t family_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physicals[p], &family_count, NULL);
        VkQueueFamilyProperties families[64];
        if (!family_count || family_count > 64) continue;
        vkGetPhysicalDeviceQueueFamilyProperties(physicals[p], &family_count, families);
        uint32_t family = UINT32_MAX;
        for (uint32_t i = 0; i < family_count; ++i)
            if (families[i].queueCount && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { family = i; break; }
        if (family == UINT32_MAX) continue;

        VkPhysicalDeviceExternalSemaphoreInfo sem_info = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        VkExternalSemaphoreProperties sem_props = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
        };
        vkGetPhysicalDeviceExternalSemaphoreProperties(physicals[p], &sem_info, &sem_props);
        VkExternalSemaphoreFeatureFlags needed = VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT |
                                                  VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT;
        if ((sem_props.externalSemaphoreFeatures & needed) != needed ||
            !(sem_props.compatibleHandleTypes & VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT)) continue;

        VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
        };
        VkPhysicalDeviceFeatures2 features = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
            .pNext = &ycbcr,
        };
        vkGetPhysicalDeviceFeatures2(physicals[p], &features);
        if (!ycbcr.samplerYcbcrConversion) continue;

        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queue_info = {
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = family,
            .queueCount = 1,
            .pQueuePriorities = &priority,
        };
        VkPhysicalDeviceSamplerYcbcrConversionFeatures enabled_ycbcr = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
            .samplerYcbcrConversion = VK_TRUE,
        };
        VkDeviceCreateInfo device_info = {
            .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
            .pNext = &enabled_ycbcr,
            .queueCreateInfoCount = 1,
            .pQueueCreateInfos = &queue_info,
            .enabledExtensionCount = 3,
            .ppEnabledExtensionNames = required,
        };
        r = vkCreateDevice(physicals[p], &device_info, NULL, &video_vk.device);
        if (r != VK_SUCCESS) {
            video_vk.device = VK_NULL_HANDLE;
            continue;
        }
        video_vk.physical = physicals[p];
        video_vk.queue_family = family;
        video_vk.timestamp_bits = families[family].timestampValidBits;
        video_vk.period = props.limits.timestampPeriod;
        vkGetDeviceQueue(video_vk.device, family, 0, &video_vk.queue);
    }
    if (!video_vk.device) return VK_ERROR_FEATURE_NOT_PRESENT;
    video_vk.properties = VIDEO_VK_FN(video_vk.device, vkGetAndroidHardwareBufferPropertiesANDROID);
    video_vk.import_fd = VIDEO_VK_FN(video_vk.device, vkImportSemaphoreFdKHR);
    video_vk.export_fd = VIDEO_VK_FN(video_vk.device, vkGetSemaphoreFdKHR);
    if (!video_vk.properties || !video_vk.import_fd || !video_vk.export_fd) return VK_ERROR_EXTENSION_NOT_PRESENT;

    VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = video_vk.queue_family,
    };
    r = vkCreateCommandPool(video_vk.device, &pool_info, NULL, &video_vk.command_pool);
    if (r != VK_SUCCESS) return r;

    VkCommandBuffer commands[VIDEO_VK_SLOTS];
    VkCommandBufferAllocateInfo command_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = video_vk.command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = VIDEO_VK_SLOTS,
    };
    r = vkAllocateCommandBuffers(video_vk.device, &command_info, commands);
    if (r != VK_SUCCESS) return r;
    for (uint32_t i = 0; i < VIDEO_VK_SLOTS; ++i) {
        struct video_vk_slot *slot = &video_vk.slots[i];
        slot->command = commands[i];
        VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if ((r = vkCreateFence(video_vk.device, &fence_info, NULL, &slot->retire)) != VK_SUCCESS) return r;
        VkSemaphoreCreateInfo semaphore_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if ((r = vkCreateSemaphore(video_vk.device, &semaphore_info, NULL, &slot->acquire)) != VK_SUCCESS) return r;
        VkExportSemaphoreCreateInfo export_info = {
            .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        VkSemaphoreCreateInfo release_info = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &export_info,
        };
        if ((r = vkCreateSemaphore(video_vk.device, &release_info, NULL, &slot->release)) != VK_SUCCESS) return r;
    }
    return VK_SUCCESS;
}

static VkResult video_vk_get_ahb_properties(AHardwareBuffer *buffer,
                                            VkAndroidHardwareBufferPropertiesANDROID *properties,
                                            VkAndroidHardwareBufferFormatPropertiesANDROID *format)
{
    *format = (VkAndroidHardwareBufferFormatPropertiesANDROID){
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
    };
    *properties = (VkAndroidHardwareBufferPropertiesANDROID){
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = format,
    };
    VkResult r = video_vk.properties(video_vk.device, buffer, properties);
    if (r) return r;
    if (!properties->memoryTypeBits || !properties->allocationSize) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    /* The AHB's formatFeatures apply exclusively to external-format images.
     * Even an RGBA8 AHB may advertise no color-attachment bit there. */
    if (format->format != VK_FORMAT_UNDEFINED) {
        VkFormatProperties caps;
        vkGetPhysicalDeviceFormatProperties(video_vk.physical, format->format, &caps);
        format->formatFeatures = caps.optimalTilingFeatures;
    }
    return VK_SUCCESS;
}

static VkResult video_vk_import_image(struct video_vk_image *image, AHardwareBuffer *buffer,
                                      const AHardwareBuffer_Desc *desc, VkImageUsageFlags usage,
                                      const VkAndroidHardwareBufferPropertiesANDROID *properties,
                                      const VkAndroidHardwareBufferFormatPropertiesANDROID *format)
{
    VkExternalFormatANDROID external_format = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,
        .externalFormat = format->externalFormat,
    };
    VkExternalMemoryImageCreateInfo external_memory = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = format->format == VK_FORMAT_UNDEFINED ? &external_format : NULL,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &external_memory,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format->format,
        .extent = {desc->width, desc->height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult r = vkCreateImage(video_vk.device, &image_info, NULL, &image->image);
    if (r != VK_SUCCESS) return r;

    VkMemoryDedicatedAllocateInfo dedicated = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .image = image->image,
    };
    VkImportAndroidHardwareBufferInfoANDROID import = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .pNext = &dedicated,
        .buffer = buffer,
    };
    VkMemoryAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &import,
        .allocationSize = properties->allocationSize,
        .memoryTypeIndex = __builtin_ctz(properties->memoryTypeBits),
    };
    r = vkAllocateMemory(video_vk.device, &alloc, NULL, &image->memory);
    if (r != VK_SUCCESS) return r;
    r = vkBindImageMemory(video_vk.device, image->image, image->memory, 0);
    if (r != VK_SUCCESS) return r;

    VkSamplerYcbcrConversionInfo conversion_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,
        .conversion = video_vk.conversion,
    };
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = (usage & VK_IMAGE_USAGE_SAMPLED_BIT) && video_vk.conversion ? &conversion_info : NULL,
        .image = image->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format->format,
        .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                       VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    /* vkAllocateMemory retains the imported AHB until vkFreeMemory. */
    return vkCreateImageView(video_vk.device, &view_info, NULL, &image->view);
}

static bool video_vk_key_equal(const struct video_vk_key *a, const struct video_vk_key *b)
{
    return a->format == b->format && a->external_format == b->external_format &&
           a->model == b->model && a->range == b->range &&
           a->components.r == b->components.r && a->components.g == b->components.g &&
           a->components.b == b->components.b && a->components.a == b->components.a &&
           a->x_chroma == b->x_chroma && a->y_chroma == b->y_chroma && a->ycbcr == b->ycbcr;
}

static VkResult video_vk_build_cache(const struct video_vk_key *key)
{
    VkResult r;
    video_vk_destroy_cache();
    if (key->ycbcr) {
        VkExternalFormatANDROID external_format = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,
            .externalFormat = key->external_format,
        };
        VkSamplerYcbcrConversionCreateInfo conversion_info = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,
            .pNext = key->format == VK_FORMAT_UNDEFINED ? &external_format : NULL,
            .format = key->format,
            .ycbcrModel = key->model,
            .ycbcrRange = key->range,
            .components = key->components,
            .xChromaOffset = key->x_chroma,
            .yChromaOffset = key->y_chroma,
            .chromaFilter = VK_FILTER_NEAREST,
            .forceExplicitReconstruction = VK_FALSE,
        };
        if ((r = vkCreateSamplerYcbcrConversion(video_vk.device, &conversion_info, NULL,
                                                 &video_vk.conversion)) != VK_SUCCESS) return r;
    }

    VkSamplerYcbcrConversionInfo sampler_conversion = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,
        .conversion = video_vk.conversion,
    };
    VkSamplerCreateInfo sampler_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .pNext = video_vk.conversion ? &sampler_conversion : NULL,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = 0.0f,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
        .unnormalizedCoordinates = VK_FALSE,
    };
    if ((r = vkCreateSampler(video_vk.device, &sampler_info, NULL, &video_vk.sampler)) != VK_SUCCESS) return r;

    VkDescriptorSetLayoutBinding binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .pImmutableSamplers = &video_vk.sampler,
    };
    VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &binding,
    };
    if ((r = vkCreateDescriptorSetLayout(video_vk.device, &layout_info, NULL,
                                          &video_vk.descriptor_layout)) != VK_SUCCESS) return r;
    VkDescriptorPoolSize pool_size = {
        .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        /* A combined immutable YCbCr sampler can use several descriptors. */
        .descriptorCount = 4 * VIDEO_VK_IMPORTS,
    };
    VkDescriptorPoolCreateInfo descriptor_pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = VIDEO_VK_IMPORTS,
        .poolSizeCount = 1,
        .pPoolSizes = &pool_size,
    };
    if ((r = vkCreateDescriptorPool(video_vk.device, &descriptor_pool_info, NULL,
                                     &video_vk.descriptor_pool)) != VK_SUCCESS) return r;
    VkDescriptorSetLayout layouts[VIDEO_VK_IMPORTS];
    for (uint32_t i = 0; i < VIDEO_VK_IMPORTS; ++i) layouts[i] = video_vk.descriptor_layout;
    VkDescriptorSet sets[VIDEO_VK_IMPORTS];
    VkDescriptorSetAllocateInfo set_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = video_vk.descriptor_pool,
        .descriptorSetCount = VIDEO_VK_IMPORTS,
        .pSetLayouts = layouts,
    };
    if ((r = vkAllocateDescriptorSets(video_vk.device, &set_info, sets)) != VK_SUCCESS) return r;

    VkAttachmentDescription attachment = {
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference color = {.attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    };
    VkRenderPassCreateInfo render_pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
    };
    if ((r = vkCreateRenderPass(video_vk.device, &render_pass_info, NULL, &video_vk.render_pass)) != VK_SUCCESS) return r;

    static const uint32_t vertex_spirv[] =
#include "uml-video.vert.inc"
    ;
    static const uint32_t fragment_spirv[] =
#include "uml-video.frag.inc"
    ;
    VkShaderModuleCreateInfo module_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(vertex_spirv),
        .pCode = vertex_spirv,
    };
    VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
    r = vkCreateShaderModule(video_vk.device, &module_info, NULL, &vertex);
    if (r != VK_SUCCESS) return r;
    module_info.codeSize = sizeof(fragment_spirv);
    module_info.pCode = fragment_spirv;
    r = vkCreateShaderModule(video_vk.device, &module_info, NULL, &fragment);
    if (r != VK_SUCCESS) {
        vkDestroyShaderModule(video_vk.device, vertex, NULL);
        return r;
    }

    VkPushConstantRange push = {.stageFlags = VK_SHADER_STAGE_VERTEX_BIT, .offset = 0, .size = sizeof(float) * 4};
    VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &video_vk.descriptor_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    };
    r = vkCreatePipelineLayout(video_vk.device, &pipeline_layout_info, NULL, &video_vk.pipeline_layout);
    if (r != VK_SUCCESS) goto pipeline_done;
    VkPipelineCacheCreateInfo cache_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    r = vkCreatePipelineCache(video_vk.device, &cache_info, NULL, &video_vk.pipeline_cache);
    if (r != VK_SUCCESS) goto pipeline_done;

    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"},
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &blend_attachment,
    };
    VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2,
        .pDynamicStates = dynamic_states,
    };
    VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = video_vk.pipeline_layout,
        .renderPass = video_vk.render_pass,
        .subpass = 0,
    };
    r = vkCreateGraphicsPipelines(video_vk.device, video_vk.pipeline_cache, 1,
                                  &pipeline_info, NULL, &video_vk.pipeline);
pipeline_done:
    vkDestroyShaderModule(video_vk.device, fragment, NULL);
    vkDestroyShaderModule(video_vk.device, vertex, NULL);
    if (r != VK_SUCCESS) return r;
    for (uint32_t i = 0; i < VIDEO_VK_IMPORTS; ++i) video_vk.inputs[i].descriptor = sets[i];
    fprintf(stderr, "UML-DISPLAY video VK pipeline format=%u external=%u ycbcr=%u model=%u range=%u\n",
            key->format, key->format == VK_FORMAT_UNDEFINED, key->ycbcr, key->model, key->range);
    video_vk.key = *key;
    video_vk.key_valid = true;
    return VK_SUCCESS;
}

static VkResult video_vk_make_key(const VkAndroidHardwareBufferFormatPropertiesANDROID *format,
                                  struct video_vk_key *key)
{
    memset(key, 0, sizeof(*key));
    key->format = format->format;
    if (format->format == VK_FORMAT_UNDEFINED) key->external_format = format->externalFormat;
    key->model = format->suggestedYcbcrModel;
    key->range = format->suggestedYcbcrRange;
    key->components = format->samplerYcbcrConversionComponents;
    key->x_chroma = format->suggestedXChromaOffset;
    key->y_chroma = format->suggestedYChromaOffset;
    VkFormatFeatureFlags positions = format->formatFeatures &
        (VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT | VK_FORMAT_FEATURE_MIDPOINT_CHROMA_SAMPLES_BIT);
    if (!(format->formatFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
        (key->format == VK_FORMAT_UNDEFINED && (!key->external_format || !positions)))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    key->ycbcr = positions != 0;
    /* The recommended chroma offsets describe the external format. An
     * equivalent VkFormat may expose only one of the two positions. */
    if (positions == VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT)
        key->x_chroma = key->y_chroma = VK_CHROMA_LOCATION_COSITED_EVEN;
    else if (positions == VK_FORMAT_FEATURE_MIDPOINT_CHROMA_SAMPLES_BIT)
        key->x_chroma = key->y_chroma = VK_CHROMA_LOCATION_MIDPOINT;
    return VK_SUCCESS;
}

static VkResult video_vk_import_acquire(struct video_vk_slot *slot, int fd)
{
    if (fd < 0) return VK_SUCCESS;
    VkImportSemaphoreFdInfoKHR import = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore = slot->acquire,
        .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        .fd = fd,
    };
    return video_vk.import_fd(video_vk.device, &import);
}

static VkResult video_vk_record(struct video_vk_slot *slot, const uint32_t crop[4],
                                uint32_t input_width, uint32_t input_height)
{
    VkResult r = vkResetCommandBuffer(slot->command, 0);
    if (r != VK_SUCCESS) return r;
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if ((r = vkBeginCommandBuffer(slot->command, &begin)) != VK_SUCCESS) return r;
    VkImageMemoryBarrier acquire[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .dstQueueFamilyIndex = video_vk.queue_family,
            .image = slot->input->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .dstQueueFamilyIndex = video_vk.queue_family,
            .image = slot->output->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        },
    };
    vkCmdPipelineBarrier(slot->command, video_acquire_stage,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 0, NULL, 0, NULL, 2, acquire);

    VkRenderPassBeginInfo render = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = video_vk.render_pass,
        .framebuffer = slot->output->framebuffer,
        .renderArea = {{0, 0}, {crop[2], crop[3]}},
    };
    if (slot->timestamps) {
        vkCmdResetQueryPool(slot->command, slot->timestamps, 0, 2);
        vkCmdWriteTimestamp(slot->command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, slot->timestamps, 0);
    }
    vkCmdBeginRenderPass(slot->command, &render, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(slot->command, VK_PIPELINE_BIND_POINT_GRAPHICS, video_vk.pipeline);
    vkCmdBindDescriptorSets(slot->command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            video_vk.pipeline_layout, 0, 1, &slot->input->descriptor, 0, NULL);
    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)crop[2],
        .height = (float)crop[3],
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {.offset = {0, 0}, .extent = {crop[2], crop[3]}};
    vkCmdSetViewport(slot->command, 0, 1, &viewport);
    vkCmdSetScissor(slot->command, 0, 1, &scissor);
    const float push[4] = {
        (float)crop[0] / (float)input_width,
        (float)crop[1] / (float)input_height,
        (float)crop[2] / (float)input_width,
        (float)crop[3] / (float)input_height,
    };
    vkCmdPushConstants(slot->command, video_vk.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(push), push);
    vkCmdDraw(slot->command, 3, 1, 0, 0);
    vkCmdEndRenderPass(slot->command);
    if (slot->timestamps)
        vkCmdWriteTimestamp(slot->command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, slot->timestamps, 1);

    VkImageMemoryBarrier release[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = 0,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = video_vk.queue_family,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .image = slot->input->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = 0,
            .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = video_vk.queue_family,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .image = slot->output->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        },
    };
    vkCmdPipelineBarrier(slot->command, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 2, release);
    return vkEndCommandBuffer(slot->command);
}

static bool video_vk_blit(AHardwareBuffer *input, AHardwareBuffer *output,
                          const uint32_t crop[4], int acquire_fd, int *release_fd_out)
{
    bool result = false;
    *release_fd_out = -1;
    struct video_vk_slot *slot = NULL;
    if (!input || !output || !crop || input == output) {
        if (acquire_fd >= 0) close(acquire_fd);
        return false;
    }
    pthread_mutex_lock(&video_vk_mutex);
    static int stats = -1;
    if (stats < 0) stats = getenv("UML_VIDEO_STATS") != NULL;
    const bool measure = stats;
    uint64_t start = video_vk_clock();
    if (!video_vk.instance) {
        VkResult init = video_vk_init();
        if (init != VK_SUCCESS) {
            video_vk_log("init", init);
            video_vk_shutdown_locked();
            goto done;
        }
    }

    AHardwareBuffer_Desc input_desc = {0}, output_desc = {0};
    AHardwareBuffer_describe(input, &input_desc);
    AHardwareBuffer_describe(output, &output_desc);
    if (!input_desc.width || !input_desc.height || !output_desc.width || !output_desc.height ||
        input_desc.layers != 1 || output_desc.layers != 1 ||
        ((input_desc.usage | output_desc.usage) & AHARDWAREBUFFER_USAGE_PROTECTED_CONTENT) ||
        output_desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM ||
        !(input_desc.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE) ||
        !(output_desc.usage & AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT) ||
        !crop[2] || !crop[3] || crop[0] > input_desc.width || crop[1] > input_desc.height ||
        crop[2] > input_desc.width - crop[0] || crop[3] > input_desc.height - crop[1] ||
        crop[2] != output_desc.width || crop[3] != output_desc.height) goto done;

    uint32_t limit = VIDEO_VK_SLOTS;
    slot = &video_vk.slots[video_vk.next_slot++ % limit];
    typedef int (*GetId)(const AHardwareBuffer *, uint64_t *);
    static GetId get_id;
    if (!get_id) get_id = (GetId)dlsym(RTLD_DEFAULT, "AHardwareBuffer_getId");
    uint64_t src=0, dst=0;
    if (!get_id || get_id(input,&src)) src=0;
    if (!get_id || get_id(output,&dst)) dst=0;
    video_vk_wait_slot(slot);
    if (measure && video_vk.timestamp_bits && !slot->timestamps) {
        VkQueryPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 };
        if (vkCreateQueryPool(video_vk.device, &info, NULL, &slot->timestamps) != VK_SUCCESS)
            slot->timestamps = VK_NULL_HANDLE;
    }
    uint64_t available = measure ? video_vk_clock() : 0;
    VkResult r;
    struct video_vk_image *source = video_vk_lookup(video_vk.inputs, src);
    bool new_input = !src || source->id != src;
    if (new_input) {
        VkAndroidHardwareBufferPropertiesANDROID in_props;
        VkAndroidHardwareBufferFormatPropertiesANDROID in_format;
        struct video_vk_key key;
        r = video_vk_get_ahb_properties(input, &in_props, &in_format);
        if (r != VK_SUCCESS) { video_vk_log("input-properties", r); goto done; }
        if ((r = video_vk_make_key(&in_format, &key)) != VK_SUCCESS) { video_vk_log("input-format", r); goto done; }
        if (!video_vk.key_valid || !video_vk_key_equal(&video_vk.key, &key)) {
            if ((r = video_vk_build_cache(&key)) != VK_SUCCESS) { video_vk_log("pipeline-cache", r); goto done; }
            source = video_vk.inputs;
        }
        video_vk_evict(source);
        VkDescriptorSet descriptor = source->descriptor;
        r = video_vk_import_image(source, input, &input_desc, VK_IMAGE_USAGE_SAMPLED_BIT, &in_props, &in_format);
        source->descriptor = descriptor;
        if (r != VK_SUCCESS) { video_vk_log("input-import", r); goto done; }
        source->id = src;
    } else ++video_vk.hits_in;
    struct video_vk_image *target = video_vk_lookup(video_vk.outputs, dst);
    if (dst && target->id == dst) ++video_vk.hits_out;
    else {
        video_vk_evict(target);
        VkAndroidHardwareBufferPropertiesANDROID output_props;
        VkAndroidHardwareBufferFormatPropertiesANDROID output_format;
        r = video_vk_get_ahb_properties(output, &output_props, &output_format);
        if (r != VK_SUCCESS) { video_vk_log("output-properties", r); goto done; }
        if (output_format.format != VK_FORMAT_R8G8B8A8_UNORM ||
            !(output_format.formatFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {
            video_vk_log("output-format", VK_ERROR_FORMAT_NOT_SUPPORTED); goto done;
        }
        r = video_vk_import_image(target, output, &output_desc, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                  &output_props, &output_format);
        if (r != VK_SUCCESS) { video_vk_log("output-import", r); goto done; }
        target->id = dst;
    }
    slot->input = source;
    slot->output = target;
    source->used = target->used = start;
    if (measure && video_vk.next_slot % 120 == 0)
        fprintf(stderr,"UML-DISPLAY vk reuse input=%u output=%u ids=%d/%d slots=%u\n",
                video_vk.hits_in, video_vk.hits_out, !!src, !!dst, limit);
    uint64_t imported = measure ? video_vk_clock() : 0;
    VkFramebufferCreateInfo framebuffer_info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = video_vk.render_pass,
        .attachmentCount = 1,
        .pAttachments = &slot->output->view,
        .width = output_desc.width,
        .height = output_desc.height,
        .layers = 1,
    };
    if (!slot->output->framebuffer && (r = vkCreateFramebuffer(video_vk.device, &framebuffer_info, NULL, &slot->output->framebuffer)) != VK_SUCCESS) {
        video_vk_log("framebuffer", r); goto done;
    }
    VkDescriptorImageInfo image_info = {
        .sampler = VK_NULL_HANDLE,
        .imageView = slot->input->view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = slot->input->descriptor,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &image_info,
    };
    if (new_input) vkUpdateDescriptorSets(video_vk.device, 1, &write, 0, NULL);
    if ((r = video_vk_record(slot, crop, input_desc.width, input_desc.height)) != VK_SUCCESS) {
        video_vk_log("record", r); goto done;
    }
    if ((r = vkResetFences(video_vk.device, 1, &slot->retire)) != VK_SUCCESS) {
        video_vk_log("reset-retire", r); goto done;
    }
    bool wait = acquire_fd >= 0;
    if ((r = video_vk_import_acquire(slot, acquire_fd)) != VK_SUCCESS) {
        video_vk_log("import-acquire-fd", r); goto done;
    }
    acquire_fd = -1; /* A successful import consumes the descriptor. */
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = wait ? 1u : 0u,
        .pWaitSemaphores = &slot->acquire,
        .pWaitDstStageMask = &video_acquire_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &slot->command,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &slot->release,
    };
    uint64_t recorded = measure ? video_vk_clock() : 0;
    if ((r = vkQueueSubmit(video_vk.queue, 1, &submit, slot->retire)) != VK_SUCCESS) {
        video_vk_log("submit", r);
        /* A submit failure leaves any imported temporary payload active. */
        video_vk_shutdown_locked();
        goto done;
    }
    slot->pending = true;
    VkSemaphoreGetFdInfoKHR fd_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = slot->release,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    int release_fd = -1;
    r = video_vk.export_fd(video_vk.device, &fd_info, &release_fd);
    if (r != VK_SUCCESS) {
        /* An export failure may leave a signaled semaphore. Drain submitted
         * work before GLES is allowed to use the same output AHB again. */
        video_vk_log("export-release-fd", r);
        video_vk_shutdown_locked();
        goto done;
    }
    /* A successful SYNC_FD export can return -1 for a completed payload. */
    if (measure) {
        static struct video_vk_window wait_slot, import, record, submit_time;
        uint64_t end = video_vk_clock();
        video_vk_sample(&wait_slot, "slot", available - start);
        video_vk_sample(&import, "ahb", imported - available);
        video_vk_sample(&record, "record", recorded - imported);
        video_vk_sample(&submit_time, "submit", end - recorded);
    }
    video_note_submit();
    *release_fd_out = release_fd;
    result = true;
done:
    if (acquire_fd >= 0) close(acquire_fd);
    if (!result && slot && video_vk.device) video_vk_destroy_cache();
    pthread_mutex_unlock(&video_vk_mutex);
    return result;
}

#endif /* UML_VIDEO_VULKAN_H */
