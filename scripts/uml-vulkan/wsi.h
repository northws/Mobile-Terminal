/* Guest-only Vulkan 1.0 WSI. wl_proxy pointers never cross into the host.
 * Use ordinary optimal images, one coherent transfer buffer per chain and
 * private SHM slots. Serial FIFO is deliberately the only present mode. */
#include <wayland-client.h>
#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#define WSI_SLOTS 4
#define WSI_USAGE (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
struct wsi_slot {
    VkImage image;
    VkDeviceMemory memory;
    struct wl_buffer *buffer;
    void *pixels;
    bool acquired, busy;
};
struct wsi_chain {
    VkDevice device;
    VkQueue queue;
    VkExtent2D extent;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkBuffer transfer;
    VkDeviceMemory staging;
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
        .minImageExtent = {1, 1}, .maxImageExtent = {2048, 2047}, .maxImageArrayLayers = 1,
        .supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .supportedUsageFlags = WSI_USAGE,
    };
    return VK_SUCCESS;
}
static VkResult wrap_vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                                         uint32_t *n, VkSurfaceFormatKHR *formats) {
    const VkSurfaceFormatKHR f = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    return enumerate(n, formats, &f, 1, sizeof(f));
}
static VkResult wrap_vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                                              uint32_t *n, VkPresentModeKHR *modes) {
    const VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    return enumerate(n, modes, &mode, 1, sizeof(mode));
}
static void wsi_global(void *data, struct wl_registry *reg, uint32_t id, const char *name, uint32_t version) {
    struct wsi_chain *c = data;
    if (!strcmp(name, "wl_shm") && !c->shm) c->shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
}
static void wsi_remove(void *data, struct wl_registry *reg, uint32_t id) {}
static const struct wl_registry_listener wsi_registry = {wsi_global, wsi_remove};
static void wsi_release(void *data, struct wl_buffer *buffer) { ((struct wsi_slot *)data)->busy = false; }
static const struct wl_buffer_listener wsi_buffer = {wsi_release};
static void wsi_done(void *data, struct wl_callback *cb, uint32_t serial) {
    ((struct wsi_chain *)data)->frame = NULL;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener wsi_frame = {wsi_done};
static void wrap_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *a) {
    struct wsi_chain *c = (void *)swapchain;
    if (!c) return;
    if (c->pool) wrap_vkDestroyCommandPool(device, c->pool, NULL);
    if (c->transfer) wrap_vkDestroyBuffer(device, c->transfer, NULL);
    if (c->staging) wrap_vkFreeMemory(device, c->staging, NULL);
    for (unsigned i = 0; i < c->count; ++i) {
        struct wsi_slot *s = c->slots+i;
        if (s->buffer) wl_buffer_destroy(s->buffer);
        if (s->pixels && s->pixels != MAP_FAILED) munmap(s->pixels, c->bytes);
        if (s->image) wrap_vkDestroyImage(device, s->image, NULL);
        if (s->memory) wrap_vkFreeMemory(device, s->memory, NULL);
    }
    if (c->frame) wl_callback_destroy(c->frame);
    if (c->surface) wl_proxy_wrapper_destroy(c->surface);
    if (c->shm) wl_shm_destroy(c->shm);
    if (c->events) wl_event_queue_destroy(c->events);
    free(c);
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
                                                   4*c->extent.width, WL_SHM_FORMAT_XRGB8888);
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
        !info->imageExtent.width || info->imageExtent.width > 2048 ||
        !info->imageExtent.height || info->imageExtent.height > 2047 || info->imageArrayLayers != 1 ||
        info->imageSharingMode != VK_SHARING_MODE_EXCLUSIVE || info->imageUsage & ~WSI_USAGE ||
        info->imageFormat != VK_FORMAT_B8G8R8A8_UNORM || info->imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR ||
        info->presentMode != VK_PRESENT_MODE_FIFO_KHR || info->preTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ||
        info->compositeAlpha != VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if (info->oldSwapchain) ((struct wsi_chain *)info->oldSwapchain)->retired = true;
    struct wsi_chain *c = calloc(1, sizeof(*c));
    if (!c) return VK_ERROR_OUT_OF_HOST_MEMORY;
    c->device = device;
    c->extent = info->imageExtent;
    c->bytes = c->extent.width*c->extent.height*4;
    c->count = info->minImageCount;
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
        .commandPool = c->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    r = wrap_vkAllocateCommandBuffers(device, &alloc, &c->cmd);
    if (r) goto error;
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
            VkResult r = wrap_vkQueueSubmit(c->queue, 1, &signal, fence);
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
static VkResult wsi_present(struct wsi_chain *c, VkQueue queue, uint32_t index, uint32_t n, const VkSemaphore *wait) {
    if (index >= c->count || !c->slots[index].acquired || queue != c->queue) return VK_ERROR_OUT_OF_DATE_KHR;
    struct wsi_slot *s = c->slots+index;
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkResult r = wrap_vkBeginCommandBuffer(c->cmd, &begin);
    if (r) return r;
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    wrap_vkCmdPipelineBarrier(c->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 1, &barrier, 0, NULL, 0, NULL);
    VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {c->extent.width, c->extent.height, 1}};
    wrap_vkCmdCopyImageToBuffer(c->cmd, s->image, VK_IMAGE_LAYOUT_GENERAL, c->transfer, 1, &copy);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    wrap_vkCmdPipelineBarrier(c->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                              0, 1, &barrier, 0, NULL, 0, NULL);
    r = wrap_vkEndCommandBuffer(c->cmd);
    if (r) return r;
    VkPipelineStageFlags *stages = n ? calloc(n, sizeof(*stages)) : NULL;
    if (n && !stages) return VK_ERROR_OUT_OF_HOST_MEMORY;
    for (uint32_t i = 0; i < n; ++i) stages[i] = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = n,
        .pWaitSemaphores = wait, .pWaitDstStageMask = stages, .commandBufferCount = 1, .pCommandBuffers = &c->cmd};
    r = wrap_vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
    free(stages);
    if (r || (r = wrap_vkQueueWaitIdle(queue))) return r;
    void *data;
    r = wrap_vkMapMemory(c->device, c->staging, 0, c->bytes, 0, &data);
    if (r) return r;
    memcpy(s->pixels, data, c->bytes);
    wrap_vkUnmapMemory(c->device, c->staging);
    while (c->frame) {
        if (wl_display_dispatch_queue(c->display, c->events) < 0) return VK_ERROR_SURFACE_LOST_KHR;
    }
    c->frame = wl_surface_frame(c->surface);
    if (!c->frame) return VK_ERROR_OUT_OF_HOST_MEMORY;
    wl_callback_add_listener(c->frame, &wsi_frame, c);
    s->acquired = false;
    s->busy = true;
    wl_surface_attach(c->surface, s->buffer, 0, 0);
    wl_surface_damage(c->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(c->surface);
    return wl_display_flush(c->display) < 0 && errno != EAGAIN ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS;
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
