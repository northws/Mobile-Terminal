/* A thread blocked inside a native idle call owns the only RPC stream.
 * A pending wait on a timeline may need a signal from a second guest thread
 * using that very stream. Fence the tail of the queue first, yielding the
 * lock between finite waits. The final driver call retains idle semantics.
 * Vulkan requires external synchronization of host access to these queues. */
static VkResult wait_tail(VkDevice device, VkQueue queue) {
    VkFenceCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    VkResult r = wrap_vkCreateFence(device, &ci, NULL, &fence);
    if (r != VK_SUCCESS) return r;
    internal_tail = true;
    r = wrap_vkQueueSubmit(queue, 0, NULL, fence);
    if (r == VK_SUCCESS) r = wrap_vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
    internal_tail = false;
    wrap_vkDestroyFence(device, fence, NULL);
    return r;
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
    pthread_mutex_lock(&lock);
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
