/* Guest-side Vulkan WSI. wl_proxy pointers never cross into the host.
 * Prefer Android-local RGBA scanout. Keep the coherent transfer buffer
 * exclusively for the portable SHM path. FIFO uses frame callbacks. MAILBOX relies on wl_buffer.release. */
#include "uml-scanout.h"
#include "uml-scanout.inc"
#include <wayland-client.h>
#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#define WSI_SLOTS 4
struct wsi_slot {
    VkImage image;
    VkDeviceMemory memory;
    struct wl_buffer *buffer;
    void *pixels;
    VkCommandBuffer cmd;
    bool acquired, busy, direct, recorded;
};
struct wsi_chain {
    VkDevice device;
    VkQueue queue;
    VkExtent2D extent;
    VkCommandPool pool;
    struct uml_scanout_v1 *scanout;
    VkFence copied;
    uint32_t family;
    bool rgba, alpha, mailbox;
    VkBuffer transfer;
    VkDeviceMemory staging;
    void *mapped;
    VkPhysicalDeviceMemoryProperties memory;
    struct wl_display *display;
    struct wl_event_queue *events;
    struct wl_surface *surface;
    struct wl_callback *frame;
    struct wl_shm *shm;
    uint32_t count, cursor, bytes;
    bool retired;
    struct wsi_slot slots[WSI_SLOTS];
};
static VkResult wrap_vkCreateWaylandSurfaceKHR(VkInstance instance, const VkWaylandSurfaceCreateInfoKHR *info,
                                               const VkAllocationCallbacks *allocator, VkSurfaceKHR *out) {
    if (!info->display || !info->surface || info->flags) return VK_ERROR_INITIALIZATION_FAILED;
    VkIcdSurfaceWayland *s = calloc(1, sizeof(*s));
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->base.platform = VK_ICD_WSI_PLATFORM_WAYLAND;
    s->display = info->display;
    s->surface = info->surface;
    *out = (VkSurfaceKHR)s;
    return VK_SUCCESS;
}
static void wrap_vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator) {
    free((void *)surface);
}
static VkBool32 wrap_vkGetPhysicalDeviceWaylandPresentationSupportKHR(VkPhysicalDevice gpu, uint32_t family,
                                                                      struct wl_display *display) {
    VkQueueFamilyProperties props[32] = {0};
    uint32_t count = 32;
    wrap_vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, props);
    return display && family < count && (props[family].queueFlags & VK_QUEUE_GRAPHICS_BIT);
}
static VkResult wrap_vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice gpu, uint32_t family,
                                                         VkSurfaceKHR surface, VkBool32 *supported) {
    *supported = wrap_vkGetPhysicalDeviceWaylandPresentationSupportKHR(gpu, family,
        ((VkIcdSurfaceWayland *)surface)->display);
    return VK_SUCCESS;
}
static VkResult wrap_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                                              VkSurfaceCapabilitiesKHR *caps) {
    *caps = (VkSurfaceCapabilitiesKHR){
        .minImageCount = 2, .maxImageCount = WSI_SLOTS, .currentExtent = {UINT32_MAX, UINT32_MAX},
        .minImageExtent = {1, 1}, .maxImageExtent = {4096, 4096}, .maxImageArrayLayers = 1,
        .supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        .supportedUsageFlags = UML_WSI_USAGE,
    };
    return VK_SUCCESS;
}
static VkResult wrap_vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                                         uint32_t *n, VkSurfaceFormatKHR *formats) {
    const VkSurfaceFormatKHR f[] = {
        {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    };
    return enumerate(n, formats, f, 2, sizeof(*f));
}
static VkResult wrap_vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                                              uint32_t *n, VkPresentModeKHR *modes) {
    const VkPresentModeKHR available[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR};
    return enumerate(n, modes, available, 2, sizeof(*available));
}
static void wsi_global(void *data, struct wl_registry *reg, uint32_t id, const char *name, uint32_t version) {
    struct wsi_chain *c = data;
    const char *mode = getenv("UML_GPU_PRESENT");
    if (!strcmp(name, uml_scanout_v1_interface.name) && !c->scanout &&
        (!mode || !strcmp(mode, "wayland")))
        c->scanout = wl_registry_bind(reg, id, &uml_scanout_v1_interface, 1);
    if (!strcmp(name, "wl_shm") && !c->shm) c->shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
}
static void wsi_remove(void *data, struct wl_registry *reg, uint32_t id) {}
static const struct wl_registry_listener wsi_registry = {wsi_global, wsi_remove};
static void wsi_release(void *data, struct wl_buffer *buffer) {
    struct wsi_slot *s = data;
    s->busy = false;
    if (s->direct) {
        wl_buffer_destroy(buffer);
        s->buffer = NULL;
    }
}
static const struct wl_buffer_listener wsi_buffer = {wsi_release};
static void wsi_done(void *data, struct wl_callback *cb, uint32_t serial) {
    ((struct wsi_chain *)data)->frame = NULL;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener wsi_frame = {wsi_done};
static VkResult wsi_scan(struct wsi_chain *c, struct wsi_slot *s, uint32_t op, VkQueue queue,
                         struct scan_request request, const VkSemaphore *wait, uint32_t *key) {
    if (request.waits > MAX_WAITS) return VK_ERROR_TOO_MANY_OBJECTS;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    request.device = object_id((uintptr_t)c->device, true);
    request.queue = object_id((uintptr_t)queue, true);
    request.image = (uintptr_t)s->image;
    input(&request, sizeof(request));
    if (request.waits) input(wait, request.waits * sizeof(*wait));
    call_host(op);
    struct scan_reply reply;
    output(&reply, sizeof(reply));
    if (!reply.status && (op == SCAN_ALLOC || op == SCAN_ALLOC_BGRA)) {
        if (!reply.image || reply.image >= MAX_OBJECTS) fail();
        clear_private(reply.image);
        clear_private((uintptr_t)(handles + reply.image));
    }
    if (!reply.status && op == SCAN_FREE) clear_private((uintptr_t)s->image);
    end_call();
    if (!reply.status) {
        if (key) memcpy(key, reply.key, sizeof(reply.key));
        if (op == SCAN_ALLOC || op == SCAN_ALLOC_BGRA || op == SCAN_FREE) {
            s->image = (VkImage)(uintptr_t)reply.image;
            s->direct = op != SCAN_FREE;
        }
    }
    return reply.status;
}
static void wrap_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *a) {
    struct wsi_chain *c = (void *)swapchain;
    if (!c) return;
    if (c->scanout) uml_scanout_v1_destroy(c->scanout);
    if (c->copied) wrap_vkDestroyFence(device, c->copied, NULL);
    if (c->pool) wrap_vkDestroyCommandPool(device, c->pool, NULL);
    if (c->transfer) wrap_vkDestroyBuffer(device, c->transfer, NULL);
    if (c->mapped) wrap_vkUnmapMemory(device, c->staging);
    if (c->staging) wrap_vkFreeMemory(device, c->staging, NULL);
    for (unsigned i = 0; i < c->count; ++i) {
        struct wsi_slot *s = c->slots+i;
        if (s->buffer) wl_buffer_destroy(s->buffer);
        if (s->pixels && s->pixels != MAP_FAILED) munmap(s->pixels, c->bytes);
        if (s->direct) wsi_scan(c, s, SCAN_FREE, NULL, (struct scan_request){0}, NULL, NULL);
        else if (s->image) wrap_vkDestroyImage(device, s->image, NULL);
        if (s->memory) wrap_vkFreeMemory(device, s->memory, NULL);
    }
    if (c->frame) wl_callback_destroy(c->frame);
    if (c->surface) wl_proxy_wrapper_destroy(c->surface);
    if (c->shm) wl_shm_destroy(c->shm);
    if (c->events) wl_event_queue_destroy(c->events);
    release_local(c);
}
static VkResult wsi_memory(struct wsi_chain *c, VkMemoryRequirements req, VkMemoryPropertyFlags flags,
                           VkDeviceMemory *out) {
    for (uint32_t i = 0; i < c->memory.memoryTypeCount; i++) {
        if (!(req.memoryTypeBits & (1u << i)) || (c->memory.memoryTypes[i].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = req.size, .memoryTypeIndex = i};
        return wrap_vkAllocateMemory(c->device, &info, NULL, out);
    }
    return VK_ERROR_FEATURE_NOT_PRESENT;
}
static VkResult wsi_slot_init(struct wsi_chain *c, struct wsi_slot *s, const VkSwapchainCreateInfoKHR *info) {
    int fd = memfd_create("uml-wsi", MFD_CLOEXEC);
    if (fd < 0) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (!ftruncate(fd, c->bytes))
        s->pixels = mmap(NULL, c->bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (s->pixels && s->pixels != MAP_FAILED) {
        struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, c->bytes);
        if (pool) {
            s->buffer = wl_shm_pool_create_buffer(pool, 0, c->extent.width, c->extent.height,
                                                   4*c->extent.width, c->alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
            wl_shm_pool_destroy(pool);
        }
    }
    close(fd);
    if (!s->buffer) return VK_ERROR_OUT_OF_HOST_MEMORY;
    wl_buffer_add_listener(s->buffer, &wsi_buffer, s);
    VkImageCreateInfo image = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = info->imageFormat, .extent = {c->extent.width, c->extent.height, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = info->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkResult r = wrap_vkCreateImage(c->device, &image, NULL, &s->image);
    if (r) return r;
    VkMemoryRequirements req = {0};
    wrap_vkGetImageMemoryRequirements(c->device, s->image, &req);
    r = wsi_memory(c, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &s->memory);
    return r ? r : wrap_vkBindImageMemory(c->device, s->image, s->memory, 0);
}
static VkResult wrap_vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                                          const VkAllocationCallbacks *a, VkSwapchainKHR *out) {
    VkIcdSurfaceWayland *surface = (void *)info->surface;
    struct wsi_device d = devices[(VK_LOADER_DATA *)device - handles];
    if (!surface || surface->base.platform != VK_ICD_WSI_PLATFORM_WAYLAND || !d.gpu ||
        !wrap_vkGetPhysicalDeviceWaylandPresentationSupportKHR(d.gpu, d.family, surface->display))
        return VK_ERROR_INITIALIZATION_FAILED;
    if (info->flags || info->minImageCount < 2 || info->minImageCount > WSI_SLOTS ||
        !info->imageExtent.width || info->imageExtent.width > 4096 ||
        !info->imageExtent.height || info->imageExtent.height > 4096 || info->imageArrayLayers != 1 ||
        info->imageSharingMode != VK_SHARING_MODE_EXCLUSIVE || info->imageUsage & ~UML_WSI_USAGE ||
        (info->imageFormat != VK_FORMAT_B8G8R8A8_UNORM && info->imageFormat != VK_FORMAT_R8G8B8A8_UNORM) ||
        info->imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
        (info->presentMode != VK_PRESENT_MODE_FIFO_KHR && info->presentMode != VK_PRESENT_MODE_MAILBOX_KHR) ||
        info->preTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ||
        (info->compositeAlpha != VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR &&
         info->compositeAlpha != VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if (info->oldSwapchain) ((struct wsi_chain *)info->oldSwapchain)->retired = true;
    struct wsi_chain *c = calloc(1, sizeof(*c));
    if (!c) return VK_ERROR_OUT_OF_HOST_MEMORY;
    c->device = device;
    c->family = d.family;
    c->alpha = info->compositeAlpha == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    c->rgba = info->imageFormat == VK_FORMAT_R8G8B8A8_UNORM;
    c->extent = info->imageExtent;
    c->bytes = c->extent.width*c->extent.height*4;
    c->mailbox = info->presentMode == VK_PRESENT_MODE_MAILBOX_KHR;
    c->count = c->mailbox && info->minImageCount < 3 ? 3 : info->minImageCount;
    c->display = surface->display;
    VkResult r = VK_ERROR_OUT_OF_HOST_MEMORY;
    c->events = wl_display_create_queue(c->display);
    c->surface = wl_proxy_create_wrapper(surface->surface);
    if (!c->events || !c->surface) goto error;
    wl_proxy_set_queue((struct wl_proxy *)c->surface, c->events);
    struct wl_display *wrapper = wl_proxy_create_wrapper(c->display);
    if (!wrapper) goto error;
    wl_proxy_set_queue((struct wl_proxy *)wrapper, c->events);
    struct wl_registry *registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    if (!registry) goto error;
    wl_registry_add_listener(registry, &wsi_registry, c);
    int sync = wl_display_roundtrip_queue(c->display, c->events);
    wl_registry_destroy(registry);
    if (sync < 0 || !c->shm) { r = VK_ERROR_SURFACE_LOST_KHR; goto error; }
    wrap_vkGetDeviceQueue(device, d.family, 0, &c->queue);
    if (c->scanout && (!c->alpha || desktop_api)) {
        struct scan_request request = {.family = d.family, .width = c->extent.width,
            .height = c->extent.height, .usage = info->imageUsage | (c->alpha ? UML_SCAN_ALPHA : 0)};
        uint32_t i = 0;
        for (; i < c->count; ++i) {
            r = wsi_scan(c, c->slots+i, c->rgba ? SCAN_ALLOC : SCAN_ALLOC_BGRA, NULL, request, NULL, NULL);
            if (r) break;
        }
        if (i == c->count) { *out = (VkSwapchainKHR)c; return VK_SUCCESS; }
        while (i) {
            r = wsi_scan(c, c->slots+--i, SCAN_FREE, NULL, (struct scan_request){0}, NULL, NULL);
            if (r) goto error;
        }
    }
    // A delta mapping downloads in 8 MiB messages. Older hosts map
    // successive windows of the same transfer buffer after the copy fence.
    _Static_assert(4096u*4096u*4u <= UML_MAP_LIMIT && UML_MAP_CHUNK <= MAX_MAPPING,
                   "WSI fallback must cover the advertised extent");
    VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    r = wrap_vkCreateFence(device, &fence, NULL, &c->copied);
    if (r) goto error;
    wrap_vkGetPhysicalDeviceMemoryProperties(d.gpu, &c->memory);
    for (uint32_t i = 0; i < c->count; ++i) {
        r = wsi_slot_init(c, c->slots+i, info);
        if (r) goto error;
    }
    VkBufferCreateInfo buffer = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = c->bytes, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    r = wrap_vkCreateBuffer(device, &buffer, NULL, &c->transfer);
    if (r) goto error;
    VkMemoryRequirements req = {0};
    wrap_vkGetBufferMemoryRequirements(device, c->transfer, &req);
    r = wsi_memory(c, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &c->staging);
    if (r) goto error;
    r = wrap_vkBindBufferMemory(device, c->transfer, c->staging, 0);
    if (r) goto error;
    VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = d.family, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    r = wrap_vkCreateCommandPool(device, &pool, NULL, &c->pool);
    if (r) goto error;
    VkCommandBufferAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = c->count};
    VkCommandBuffer commands[WSI_SLOTS];
    r = wrap_vkAllocateCommandBuffers(device, &alloc, commands);
    if (r) goto error;
    for (uint32_t index = 0; index < c->count; ++index) c->slots[index].cmd = commands[index];
    *out = (VkSwapchainKHR)c;
    return VK_SUCCESS;
error:
    wrap_vkDestroySwapchainKHR(device, (VkSwapchainKHR)c, a);
    return r;
}
static VkResult wrap_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR chain, uint32_t *n, VkImage *images) {
    struct wsi_chain *c = (void *)chain;
    VkImage list[WSI_SLOTS];
    for (uint32_t i = 0; i < c->count; i++) list[i] = c->slots[i].image;
    return enumerate(n, images, list, c->count, sizeof(*images));
}
static uint64_t wsi_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
// Cooperate with an application's reader thread without dispatching its events.
static VkResult wsi_wait(struct wsi_chain *c, uint64_t start, uint64_t timeout) {
    if (wl_display_prepare_read_queue(c->display, c->events))
        return wl_display_dispatch_queue_pending(c->display, c->events) < 0 ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS;
    struct pollfd fd = {.fd = wl_display_get_fd(c->display), .events = POLLIN};
    if (wl_display_flush(c->display) < 0) {
        if (errno != EAGAIN) { wl_display_cancel_read(c->display); return VK_ERROR_SURFACE_LOST_KHR; }
        fd.events |= POLLOUT;
    }
    uint64_t elapsed = wsi_now() - start;
    uint64_t left = elapsed < timeout ? timeout - elapsed : 0;
    struct timespec t = {.tv_sec = left/1000000000, .tv_nsec = left%1000000000};
    int n = ppoll(&fd, 1, timeout == UINT64_MAX ? NULL : &t, NULL);
    if (n > 0 && (fd.revents & POLLIN)) {
        if (wl_display_read_events(c->display) < 0) return VK_ERROR_SURFACE_LOST_KHR;
    } else {
        int err = errno;
        wl_display_cancel_read(c->display);
        if (!n) return timeout ? VK_TIMEOUT : VK_NOT_READY;
        if ((n < 0 && err != EINTR) || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) return VK_ERROR_SURFACE_LOST_KHR;
    }
    return VK_SUCCESS;
}
static VkResult wrap_vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR chain, uint64_t timeout,
                                           VkSemaphore semaphore, VkFence fence, uint32_t *index) {
    struct wsi_chain *c = (void *)chain;
    if (c->retired) return VK_ERROR_OUT_OF_DATE_KHR;
    uint64_t start = wsi_now();
    for (;;) {
        if (wl_display_dispatch_queue_pending(c->display, c->events) < 0) return VK_ERROR_SURFACE_LOST_KHR;
        for (uint32_t j = 0; j < c->count; j++) {
            uint32_t i = (c->cursor+j)%c->count;
            struct wsi_slot *s = c->slots+i;
            if (s->busy || s->acquired) continue;
            VkSubmitInfo signal = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .signalSemaphoreCount = semaphore ? 1u : 0u, .pSignalSemaphores = semaphore ? &semaphore : NULL};
            VkResult r;
            if (s->direct) {
                // Flush wl_buffer.destroy before waiting for compositor retirement.
                if (wl_display_flush(c->display) < 0) {
                    if (errno != EAGAIN) return VK_ERROR_SURFACE_LOST_KHR;
                    r = wsi_wait(c, start, timeout);
                    if (r) return r;
                    continue;
                }
                uint64_t elapsed = wsi_now() - start;
                struct scan_request request = {.signal = (uintptr_t)semaphore, .fence = (uintptr_t)fence,
                    .timeout = elapsed < timeout ? timeout - elapsed : 0};
                r = wsi_scan(c, s, SCAN_ACQUIRE, c->queue, request, NULL, NULL);
            } else {
                internal_tail = true;
                r = wrap_vkQueueSubmit(c->queue, 1, &signal, fence);
                internal_tail = false;
            }
            if (r) return r;
            s->acquired = true;
            c->cursor = (i+1)%c->count;
            *index = i;
            return VK_SUCCESS;
        }
        VkResult r = wsi_wait(c, start, timeout);
        if (r) return r;
    }
}
static VkResult record_copy(struct wsi_chain *c, struct wsi_slot *s) {
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VkResult r = wrap_vkBeginCommandBuffer(s->cmd, &begin);
    if (r) return r;
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    wrap_vkCmdPipelineBarrier(s->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 1, &barrier, 0, NULL, 0, NULL);
    VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {c->extent.width, c->extent.height, 1}};
    wrap_vkCmdCopyImageToBuffer(s->cmd, s->image, VK_IMAGE_LAYOUT_GENERAL, c->transfer, 1, &copy);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    wrap_vkCmdPipelineBarrier(s->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              0, 1, &barrier, 0, NULL, 0, NULL);
    return wrap_vkEndCommandBuffer(s->cmd);
}
static VkResult wsi_copy(struct wsi_chain *c, struct wsi_slot *s, VkQueue queue, uint32_t n, const VkSemaphore *wait) {
    VkResult r;
    if (!s->recorded) {
        r = record_copy(c, s);
        if (r) return r;
        s->recorded = true;
    }
    VkPipelineStageFlags local[16];
    VkPipelineStageFlags *stages = n <= 16 ? local : calloc(n, sizeof(*stages));
    if (n && !stages) return VK_ERROR_OUT_OF_HOST_MEMORY;
    for (uint32_t i = 0; i < n; ++i) stages[i] = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = n,
        .pWaitSemaphores = wait, .pWaitDstStageMask = stages, .commandBufferCount = 1, .pCommandBuffers = &s->cmd};
    r = wrap_vkQueueSubmit(queue, 1, &submit, c->copied);
    if (stages != local) free(stages);
    if (r || (r = wrap_vkWaitForFences(c->device, 1, &c->copied, VK_TRUE, UINT64_MAX)) ||
        (r = wrap_vkResetFences(c->device, 1, &c->copied))) return r;
    /* wsi_memory requires HOST_COHERENT. Fence completion synchronizes
     * subsequent frames. The initial map downloads the first copy. */
    const bool windowed = !use_delta && c->bytes > MAX_MAPPING;
    for (uint32_t off = 0; off < c->bytes;) {
        uint32_t bytes = c->bytes - off;
        if (windowed && bytes > UML_MAP_CHUNK) bytes = UML_MAP_CHUNK;
        void *data = c->mapped;
        if (!data) {
            r = wrap_vkMapMemory(c->device, c->staging, off, bytes, 0, &data);
            if (r) return r;
            if (!windowed) c->mapped = data;
        }
        uint32_t *dst = (uint32_t *)s->pixels + off/4;
        if (c->rgba) {
            const uint32_t *src = data;
            uint32_t i = 0;
#if defined(__aarch64__)
            const uint8x16_t swap = {2,1,0,3,6,5,4,7,10,9,8,11,14,13,12,15};
            for (; i + 4 <= bytes/4; i += 4) {
                uint8x16_t pixels = vld1q_u8((const uint8_t *)(src + i));
                vst1q_u8((uint8_t *)(dst + i), vqtbl1q_u8(pixels, swap));
            }
#endif
            for (; i < bytes/4; ++i)
                dst[i] = (src[i] & 0xff00ff00u) | ((src[i] & 255u) << 16) | ((src[i] >> 16) & 255u);
        } else memcpy(dst, data, bytes);
        if (windowed) wrap_vkUnmapMemory(c->device, c->staging);
        off += bytes;
    }
    return VK_SUCCESS;
}
static VkResult wsi_commit(struct wsi_chain *c, struct wsi_slot *s) {
    // In MAILBOX mode the compositor can replace pending surface content.
    // Keep every committed slot busy until its own wl_buffer.release.
    if (!c->mailbox) {
        c->frame = wl_surface_frame(c->surface);
        if (!c->frame) return VK_ERROR_OUT_OF_HOST_MEMORY;
        wl_callback_add_listener(c->frame, &wsi_frame, c);
    }
    s->acquired = false;
    s->busy = true;
    wl_surface_attach(c->surface, s->buffer, 0, 0);
    wl_surface_damage(c->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(c->surface);
    return wl_display_flush(c->display) < 0 && errno != EAGAIN ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS;
}
static VkResult wsi_present(struct wsi_chain *c, VkQueue queue, uint32_t index, uint32_t n, const VkSemaphore *wait) {
    struct wsi_queue q = queues[(VK_LOADER_DATA *)queue - handles];
    if (index >= c->count || !c->slots[index].acquired || q.device != c->device || q.family != c->family)
        return VK_ERROR_OUT_OF_DATE_KHR;
    struct wsi_slot *s = c->slots+index;
    while (c->frame) {
        if (wl_display_dispatch_queue(c->display, c->events) < 0) return VK_ERROR_SURFACE_LOST_KHR;
    }
    if (s->direct) {
        uint32_t key[4];
        VkResult status = wsi_scan(c, s, SCAN_PRESENT, queue, (struct scan_request){.waits = n}, wait, key);
        if (status) return status;
        s->buffer = uml_scanout_v1_create_buffer(c->scanout, key[0], key[1], key[2], key[3]);
        if (!s->buffer) return VK_ERROR_OUT_OF_HOST_MEMORY;
        wl_buffer_add_listener(s->buffer, &wsi_buffer, s);
    } else {
        VkResult status = wsi_copy(c, s, queue, n, wait);
        if (status) return status;
    }
    return wsi_commit(c, s);
}
static VkResult wrap_vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *info) {
    VkResult result = VK_SUCCESS;
    for (uint32_t i = 0; i < info->swapchainCount; i++) {
        VkResult r = wsi_present((void *)info->pSwapchains[i], queue, info->pImageIndices[i],
                                 i ? 0 : info->waitSemaphoreCount, i ? NULL : info->pWaitSemaphores);
        if (info->pResults) info->pResults[i] = r;
        if (!result) result = r;
    }
    return result;
}
