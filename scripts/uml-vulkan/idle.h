/* A thread blocked inside a native idle call owns the only RPC stream.
 * A pending wait on a timeline may need a signal from a second guest thread
 * using that very stream. Fence the tail of the queue first, yielding the
 * lock between finite waits. The final driver call retains idle semantics.
 * Vulkan requires external synchronization of host access to these queues. */
static VkFence tail_fences[MAX_OBJECTS];
static bool tail_pending[MAX_OBJECTS];
static VkResult wait_tail(VkDevice device, VkQueue queue) {
    VkFence *tail = &tail_fences[(VK_LOADER_DATA *)queue - handles];
    bool *pending = &tail_pending[(VK_LOADER_DATA *)queue - handles];
    VkResult result;
    if (*pending) {
        internal_tail = true;
        result = wrap_vkWaitForFences(device, 1, tail, VK_TRUE, UINT64_MAX);
        internal_tail = false;
        if (result != VK_SUCCESS) return result;
        *pending = false;
    }
    if (*tail) {
        result = wrap_vkResetFences(device, 1, tail);
    } else {
        VkFenceCreateInfo info = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence;
        result = wrap_vkCreateFence(device, &info, NULL, &fence);
        if (result == VK_SUCCESS) *tail = fence;
    }
    if (result != VK_SUCCESS) return result;
    internal_tail = true;
    result = wrap_vkQueueSubmit(queue, 0, NULL, *tail);
    if (result == VK_SUCCESS) {
        result = wrap_vkWaitForFences(device, 1, tail, VK_TRUE, UINT64_MAX);
        *pending = result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST;
    }
    internal_tail = false;
    if (result != VK_SUCCESS && !*pending) {
        wrap_vkDestroyFence(device, *tail, NULL);
        *tail = VK_NULL_HANDLE;
    }
    return result;
}
static void wrap_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator) {
    if (!device) return;
    uint32_t first = devices[(VK_LOADER_DATA *)device - handles].first_queue;
    for (uint32_t id = first; id; id = next_queue[id]) {
        if (tail_fences[id]) {
            wrap_vkDestroyFence(device, tail_fences[id], NULL);
            tail_fences[id] = VK_NULL_HANDLE;
            tail_pending[id] = false;
        }
    }
    direct_vkDestroyDevice(device, allocator);
}
static VkResult wrap_vkQueueWaitIdle(VkQueue queue) {
    VkDevice device = queues[(VK_LOADER_DATA *)queue - handles].device;
    if (devices[(VK_LOADER_DATA *)device - handles].timeline) {
        VkResult r = wait_tail(device, queue);
        if (r != VK_SUCCESS) return r;
    }
    return direct_vkQueueWaitIdle(queue);
}
static VkResult wrap_vkDeviceWaitIdle(VkDevice device) {
    enter_call();
    struct wsi_device d = devices[(VK_LOADER_DATA *)device - handles];
    pthread_mutex_unlock(&lock);
    /* New queries can only prepend to the list. The captured chain is stable
     * until device destruction, which the caller must synchronize. */
    if (d.timeline) for (uint32_t id=d.first_queue; id; id=next_queue[id]) {
        VkResult r = wait_tail(device, (VkQueue)&handles[id]);
        if (r != VK_SUCCESS) return r;
    }
    return direct_vkDeviceWaitIdle(device);
}
