/* Android only. No Linux guest fd, gralloc handle or native pointer is
 * accepted. An image is registered in the same typed table as regular images. */
#include "../uml-send-frame.c"
#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>

#define DEVICE_FN(d, fn) ((PFN_##fn)DRIVER(vkGetDeviceProcAddr)(d, #fn))
#define SCAN_SLOTS 16
struct scan_slot {
    VkDevice device;
    VkImage image, bgra;
    VkDeviceMemory memory, bgra_memory;
    AHardwareBuffer *buffer;
    VkCommandPool pool;
    VkCommandBuffer acquire, release;
    VkFence submitted;
    VkSemaphore ready;
    PFN_vkGetSemaphoreFdKHR export_fd;
    int retired;
    uint32_t family, w, h, frames;
    bool pending, acquired, alpha;
};
static struct scan_slot slots[SCAN_SLOTS];

static bool available(VkExtensionProperties *props, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(props[i].extensionName, name)) return true;
    return false;
}
static VkResult create_device(VkPhysicalDevice gpu, VkDeviceCreateInfo *info,
                              const VkAllocationCallbacks *allocator, VkDevice *out) {
    const char *names[21];
    const char *const *original = info->ppEnabledExtensionNames;
    uint32_t required = info->enabledExtensionCount;
    if (required > 16) fail();
    uint32_t n = 0;
    bool sync = false;
    if (getenv("UML_DISPLAY_SOCKET") && getenv("UML_WAYLAND")) {
        VkExtensionProperties props[512];
        uint32_t count = 512;
        if (!DRIVER(vkEnumerateDeviceExtensionProperties)(gpu, NULL, &count, props) &&
            available(props, count, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME)) {
            if (!turnip && available(props, count, VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME)) {
                names[n++] = VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME;
            } else if (turnip && available(props, count, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
                       available(props, count, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME) &&
                       available(props, count, VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME)) {
                names[n++] = VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME;
                names[n++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
                names[n++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
            }
            if (n) {
                names[n++] = VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME;
                sync = available(props, count, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
                if (sync) names[n++] = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
                for (uint32_t i=0; i<required; ++i) {
                    uint32_t j = 0;
                    while (j<n && strcmp(names[j],original[i])) ++j;
                    if (j==n) names[n++] = original[i];
                }
                info->enabledExtensionCount = n;
                info->ppEnabledExtensionNames = names;
            }
        }
    }
    VkResult r = DRIVER(vkCreateDevice)(gpu, info, allocator, out);
    if (r != VK_SUCCESS && n) {
        info->enabledExtensionCount = required;
        info->ppEnabledExtensionNames = original;
        n = 0;
        r = DRIVER(vkCreateDevice)(gpu, info, allocator, out);
    }
    // The normal dispatch path records these bits on the new device ID.
    scan_gpu = gpu;
    scan_enabled = !r && n;
    sync_enabled = scan_enabled && sync;
    return r;
}

static void free_scan(struct scan_slot *s) {
    VkDevice d = s->device;
    if (s->pending && DRIVER(vkWaitForFences)(d, 1, &s->submitted, VK_TRUE, 3000000000ull)) fail();
    if (s->retired >= 0) close(s->retired);
    if (s->ready) DRIVER(vkDestroySemaphore)(d, s->ready, NULL);
    if (s->submitted) DRIVER(vkDestroyFence)(d, s->submitted, NULL);
    if (s->pool) DRIVER(vkDestroyCommandPool)(d, s->pool, NULL);
    if (s->bgra) DRIVER(vkDestroyImage)(d, s->bgra, NULL);
    if (s->bgra_memory) DRIVER(vkFreeMemory)(d, s->bgra_memory, NULL);
    if (s->image) DRIVER(vkDestroyImage)(d, s->image, NULL);
    if (s->memory) DRIVER(vkFreeMemory)(d, s->memory, NULL);
    if (s->buffer) AHardwareBuffer_release(s->buffer);
    *s = (struct scan_slot){0};
}

/* Turnip/KGSL has dma-buf import but no Android gralloc backend. Only accept
 * single-plane linear RGBA with exactly matching stride, offset and size. */
struct native_layout { int version, num_fds, num_ints, data[]; };
extern const struct native_layout *AHardwareBuffer_getNativeHandle(const AHardwareBuffer *);
static VkResult bind_scan(struct scan_slot *s, uint32_t usage) {
    VkDevice d = s->device;
    AHardwareBuffer_Desc desc = {.width = s->w, .height = s->h, .layers = 1,
        .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE};
    if (turnip) {
        // Linear gralloc can allocate only the visible rows. KGSL requires
        // the final slice's padded storage even with an explicit row pitch.
        desc.height = (s->h + 15u) & ~15u;
        desc.usage |= AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
    }
    if (AHardwareBuffer_allocate(&desc, &s->buffer)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    AHardwareBuffer_describe(s->buffer, &desc);
    // Gralloc and Turnip can use different alignment for the same width.
    // Describe the actual linear plane rather than guessing the GPU pitch.
    VkSubresourceLayout plane = {.rowPitch = (uint64_t)desc.stride * 4};
    VkImageDrmFormatModifierExplicitCreateInfoEXT linear = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
        .drmFormatModifier = 0, .drmFormatModifierPlaneCount = 1, .pPlaneLayouts = &plane};
    VkExternalMemoryImageCreateInfo external = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = turnip ? &linear : NULL,
        .handleTypes = turnip ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT :
                               VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
    VkImageCreateInfo image = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &external,
        .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {s->w, s->h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = turnip ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_OPTIMAL,
        .usage = usage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkResult r = DRIVER(vkCreateImage)(d, &image, NULL, &s->image);
    if (r) return r;
    VkMemoryDedicatedAllocateInfo dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = s->image};
    VkImportAndroidHardwareBufferInfoANDROID ahb = {.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .pNext = &dedicated, .buffer = s->buffer};
    VkImportMemoryFdInfoKHR dma = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, .pNext = &dedicated,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, .fd = -1};
    VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    if (turnip) {
        const struct native_layout *handle = AHardwareBuffer_getNativeHandle(s->buffer);
        if (!handle || handle->num_fds < 1 || handle->data[0] < 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        int fd = handle->data[0];
        off_t size = lseek(fd, 0, SEEK_END);
        if (size <= 0 || lseek(fd, 0, SEEK_SET)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        VkImageSubresource sub = {.aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT};
        VkSubresourceLayout layout;
        VkMemoryRequirements req;
        DRIVER(vkGetImageMemoryRequirements)(d, s->image, &req);
        DRIVER(vkGetImageSubresourceLayout)(d, s->image, &sub, &layout);
        if (layout.offset || layout.rowPitch != (uint64_t)desc.stride * 4 || req.size > (uint64_t)size) {
            fprintf(stderr, "UML-DISPLAY dma layout pitch=%llu stride=%u size=%lld need=%llu\n",
                    (unsigned long long)layout.rowPitch, desc.stride, (long long)size, (unsigned long long)req.size);
            return VK_ERROR_FORMAT_NOT_SUPPORTED;
        }
        PFN_vkGetMemoryFdPropertiesKHR query = DEVICE_FN(d, vkGetMemoryFdPropertiesKHR);
        VkMemoryFdPropertiesKHR props = {.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
        if (!query || query(d, dma.handleType, fd, &props)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        uint32_t bits = props.memoryTypeBits & req.memoryTypeBits;
        if (!bits || (dma.fd = fcntl(fd, F_DUPFD_CLOEXEC, 0)) < 0) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        alloc.pNext = &dma;
        alloc.allocationSize = size;
        alloc.memoryTypeIndex = __builtin_ctz(bits);
    } else {
        PFN_vkGetAndroidHardwareBufferPropertiesANDROID query = DEVICE_FN(d, vkGetAndroidHardwareBufferPropertiesANDROID);
        VkAndroidHardwareBufferPropertiesANDROID props = {.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
        if (!query || query(d, s->buffer, &props) || !props.memoryTypeBits) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
        alloc.pNext = &ahb;
        alloc.allocationSize = props.allocationSize;
        alloc.memoryTypeIndex = __builtin_ctz(props.memoryTypeBits);
    }
    r = DRIVER(vkAllocateMemory)(d, &alloc, NULL, &s->memory);
    if (r && dma.fd >= 0) close(dma.fd);
    return r ? r : DRIVER(vkBindImageMemory)(d, s->image, s->memory, 0);
}

/* ANGLE Wayland uses BGRA. Keep the application image in that format and
 * blit into the imported RGBA AHB in the existing release submission. */
static VkResult bind_bgra(struct scan_slot *s, VkPhysicalDevice gpu, uint32_t usage) {
    VkFormatProperties src, dst;
    DRIVER(vkGetPhysicalDeviceFormatProperties)(gpu, VK_FORMAT_B8G8R8A8_UNORM, &src);
    DRIVER(vkGetPhysicalDeviceFormatProperties)(gpu, VK_FORMAT_R8G8B8A8_UNORM, &dst);
    if (!(src.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
        !((turnip ? dst.linearTilingFeatures : dst.optimalTilingFeatures) & VK_FORMAT_FEATURE_BLIT_DST_BIT))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkImageCreateInfo image = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM, .extent = {s->w, s->h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkResult r = DRIVER(vkCreateImage)(s->device, &image, NULL, &s->bgra);
    if (r) return r;
    VkMemoryRequirements req;
    DRIVER(vkGetImageMemoryRequirements)(s->device, s->bgra, &req);
    VkPhysicalDeviceMemoryProperties memory;
    DRIVER(vkGetPhysicalDeviceMemoryProperties)(gpu, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if (!(req.memoryTypeBits & (1u << i)) || !(memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) continue;
        VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .memoryTypeIndex = i,
            .allocationSize = req.size};
        r = DRIVER(vkAllocateMemory)(s->device, &alloc, NULL, &s->bgra_memory);
        return r ? r : DRIVER(vkBindImageMemory)(s->device, s->bgra, s->bgra_memory, 0);
    }
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
static VkImage app_image(struct scan_slot *s) { return s->bgra ? s->bgra : s->image; }
static void blit_bgra(struct scan_slot *s, VkCommandBuffer cmd) {
    VkImageMemoryBarrier barriers[2] = {{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, .image = s->bgra,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    barriers[1] = barriers[0];
    barriers[1].image = s->image;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barriers[1].srcAccessMask = 0;
    barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    DRIVER(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, NULL, 0, NULL, 2, barriers);
    VkImageBlit region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .srcOffsets[1] = {(int32_t)s->w, (int32_t)s->h, 1}};
    region.dstSubresource = region.srcSubresource;
    region.dstOffsets[1] = region.srcOffsets[1];
    DRIVER(vkCmdBlitImage)(cmd, s->bgra, VK_IMAGE_LAYOUT_GENERAL, s->image, VK_IMAGE_LAYOUT_GENERAL,
                           1, &region, VK_FILTER_NEAREST);
}
static VkResult ownership(struct scan_slot *s, bool acquire) {
    VkCommandBuffer *cmd = acquire ? &s->acquire : &s->release;
    VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = s->pool, .commandBufferCount = 1, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkResult r = DRIVER(vkAllocateCommandBuffers)(s->device, &alloc, cmd);
    if (r) return r;
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if ((r = DRIVER(vkBeginCommandBuffer)(*cmd, &begin))) return r;
    if (!acquire && s->bgra) blit_bgra(s, *cmd);
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .image = s->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcAccessMask = acquire ? 0 : VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = acquire ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : 0,
        .srcQueueFamilyIndex = acquire ? VK_QUEUE_FAMILY_FOREIGN_EXT : s->family,
        .dstQueueFamilyIndex = acquire ? s->family : VK_QUEUE_FAMILY_FOREIGN_EXT};
    DRIVER(vkCmdPipelineBarrier)(*cmd,
                                acquire ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT :
                                    (s->bgra ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT),
                                acquire ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                0, 0, NULL, 0, NULL, 1, &barrier);
    return DRIVER(vkEndCommandBuffer)(*cmd);
}
static VkResult init_scan(struct scan_slot *s, uint32_t usage, bool sync_fd, VkPhysicalDevice bgra_gpu) {
    VkResult r = bind_scan(s, bgra_gpu ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : usage);
    if (!r && bgra_gpu) r = bind_bgra(s, bgra_gpu, usage);
    if (r) return r;
    VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = s->family};
    if ((r = DRIVER(vkCreateCommandPool)(s->device, &pool, NULL, &s->pool)) ||
        (r = ownership(s, true)) || (r = ownership(s, false))) return r;
    VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if ((r = DRIVER(vkCreateFence)(s->device, &fence, NULL, &s->submitted))) return r;
    if (sync_fd && (s->export_fd = DEVICE_FN(s->device, vkGetSemaphoreFdKHR))) {
        VkExportSemaphoreCreateInfo export = {.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
        VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &export};
        if (DRIVER(vkCreateSemaphore)(s->device, &sem, NULL, &s->ready)) s->ready = VK_NULL_HANDLE;
    }
    return VK_SUCCESS;
}
static VkResult acquire_scan(struct scan_slot *s, VkQueue queue, struct scan_request *r) {
    if (s->acquired) fail();
    if (s->retired >= 0) {
        struct pollfd fd = {.fd = s->retired, .events = POLLIN};
        uint64_t bounded = r->timeout > 3000000000ull ? 3000000000ull : r->timeout;
        struct timespec t = {.tv_sec = bounded / 1000000000, .tv_nsec = bounded % 1000000000};
        int status = ppoll(&fd, 1, &t, NULL);
        if (status < 0 || (status && !(fd.revents & POLLIN))) return VK_ERROR_SURFACE_LOST_KHR;
        if (!status && r->timeout > bounded) return VK_ERROR_SURFACE_LOST_KHR;
        if (!status) return r->timeout ? VK_TIMEOUT : VK_NOT_READY;
        close(s->retired);
        s->retired = -1;
    }
    if (s->pending) {
        VkResult status = DRIVER(vkWaitForFences)(s->device, 1, &s->submitted, VK_TRUE, r->timeout);
        if (status) return status == VK_TIMEOUT && !r->timeout ? VK_NOT_READY : status;
        s->pending = false;
        if ((status = DRIVER(vkResetFences)(s->device, 1, &s->submitted))) return status;
    }
    VkSemaphore sem = r->signal ? (VkSemaphore)lookup(r->signal, T_VkSemaphore)->handle : VK_NULL_HANDLE;
    VkFence fence = r->fence ? (VkFence)lookup(r->fence, T_VkFence)->handle : VK_NULL_HANDLE;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .signalSemaphoreCount = sem ? 1u : 0u,
        .pSignalSemaphores = &sem, .commandBufferCount = s->frames ? 1u : 0u, .pCommandBuffers = &s->acquire};
    VkResult result = DRIVER(vkQueueSubmit)(queue, 1, &submit, fence);
    s->acquired = !result;
    return result;
}
static VkResult present_scan(struct scan_slot *s, VkQueue queue, uint32_t n, VkSemaphore *wait, uint32_t *key) {
    if (!s->acquired || s->pending || s->retired >= 0) fail();
    VkPipelineStageFlags stages[MAX_WAITS];
    for (uint32_t i = 0; i < n; ++i) stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = n,
        .pWaitSemaphores = wait, .pWaitDstStageMask = stages, .commandBufferCount = 1, .pCommandBuffers = &s->release,
        .signalSemaphoreCount = s->ready ? 1u : 0u, .pSignalSemaphores = &s->ready};
    VkResult result = DRIVER(vkQueueSubmit)(queue, 1, &submit, s->submitted);
    if (result) return result;
    s->pending = true;
    s->acquired = false;
    int fd = -1;
    if (s->ready) {
        VkSemaphoreGetFdInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
            .semaphore = s->ready, .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
        result = s->export_fd(s->device, &info, &fd);
        if (result) return result;
    } else if ((result = DRIVER(vkWaitForFences)(s->device, 1, &s->submitted, VK_TRUE, 3000000000ull))) return result;
    if (getrandom(key, 16, 0) != 16) fail();
    key[0] |= 1;
    uint32_t header[] = {key[0], s->w, s->h, 0x574c0000u | s->alpha, key[1], key[2], key[3]};
    // The Wayland source rectangle stays at the visible height. Only the
    // Android importer needs the physical texture height to normalize UVs.
    if (turnip && (s->h & 15u)) header[3] |= 8u;
    bool sent = uml_send_buffer(s->buffer, header, sizeof(header), &s->retired, fd);
    if (fd >= 0) close(fd);
    ++s->frames;
    if (!sent || s->frames == 1 || s->frames % 30 == 0)
        fprintf(stderr, "UML-DISPLAY vk %s %ux%u slot=%u syncfd=%d sent=%d bgra=%d\n",
                turnip ? "dma" : "AHB", s->w, s->h, s->frames, fd >= 0, sent, !!s->bgra);
    return sent ? VK_SUCCESS : VK_ERROR_SURFACE_LOST_KHR;
}
static void scanout(uint32_t op) {
    struct scan_request r;
    input(&r, sizeof(r));
    if (r.waits > MAX_WAITS || (op != SCAN_PRESENT && r.waits)) fail();
    VkSemaphore *wait = pull(r.waits * sizeof(*wait));
    objects(wait, r.waits, T_VkSemaphore, false);
    check_end();
    struct object *device = lookup(r.device, T_VkDevice);
    VkDevice d = (VkDevice)device->handle;
    struct scan_reply reply = {.status = VK_ERROR_FEATURE_NOT_PRESENT};
    if (op == SCAN_ALLOC || op == SCAN_ALLOC_BGRA) {
        bool alpha = (r.usage & UML_SCAN_ALPHA) != 0;
        r.usage &= ~UML_SCAN_ALPHA;
        if (alpha && !desktop_api) fail();
        if (!r.width || r.width > 4096 || !r.height || r.height > 4096 || r.family >= 32 ||
            (r.usage & ~UML_WSI_USAGE)) fail();
        if ((alpha && turnip && (r.height & 15u)) || r.width * r.height > 8388608u) {
            reply.status = VK_ERROR_FORMAT_NOT_SUPPORTED;
            output(&reply, sizeof(reply));
            return;
        }
        for (unsigned i = 0; i < SCAN_SLOTS && device->scan; ++i) {
            struct scan_slot *s = slots + i;
            if (s->device) continue;
            *s = (struct scan_slot){.device = d, .family = r.family, .w = r.width, .h = r.height, .retired = -1, .alpha = alpha};
            reply.status = init_scan(s, r.usage, device->sync_fd, op == SCAN_ALLOC_BGRA ? device->gpu : NULL);
            if (reply.status) free_scan(s);
            else reply.image = store((uintptr_t)app_image(s), T_VkImage);
            break;
        }
        if (reply.status) fprintf(stderr, "UML-DISPLAY vk %s shm fallback=%d\n", turnip ? "dma" : "AHB", reply.status);
    } else {
        VkImage image = (VkImage)lookup(r.image, T_VkImage)->handle;
        struct scan_slot *s = NULL;
        for (unsigned i = 0; i < SCAN_SLOTS; ++i)
            if (slots[i].device == d && app_image(slots+i) == image) s = slots + i;
        if (!s) fail();
        if (op == SCAN_FREE) {
            free_scan(s);
            forget(r.image);
            reply.status = VK_SUCCESS;
        } else {
            struct object *queue = lookup(r.queue, T_VkQueue);
            if (queue->owner != r.device || queue->family != s->family) fail();
            VkQueue q = (VkQueue)queue->handle;
            if (op == SCAN_ACQUIRE) reply.status = acquire_scan(s, q, &r);
            else if (op == SCAN_PRESENT) reply.status = present_scan(s, q, r.waits, wait, reply.key);
            else fail();
        }
    }
    output(&reply, sizeof(reply));
}
