/* Old disks never send NEGOTIATE_API. Only the opt-in profile can select 1.4. */
static uint32_t guest_api(void) {
    const char *profile = getenv("UML_VK_API");
    return profile && !strcmp(profile, "1.4") ? VK_API_VERSION_1_4 : VK_API_VERSION_1_1;
}
static bool negotiate_api(void) {
    uint32_t version;
    call_host(NEGOTIATE_API);
    output(&version, sizeof(version));
    return version >= VK_API_VERSION_1_4;
}
static VkResult wrap_vkMapMemory2(VkDevice device, const VkMemoryMapInfo *info, void **out) {
    if (!info || info->pNext || info->flags) return VK_ERROR_FEATURE_NOT_PRESENT;
    return wrap_vkMapMemory(device, info->memory, info->offset, info->size, 0, out);
}
static VkResult wrap_vkUnmapMemory2(VkDevice device, const VkMemoryUnmapInfo *info) {
    if (!info || info->pNext || info->flags) return VK_ERROR_FEATURE_NOT_PRESENT;
    (void)device;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    drop_map(info->memory);
    end_call();
    return VK_SUCCESS;
}
static struct feature14 requested_features14(const void *chain) {
    struct feature14 f = empty_features14();
    const VkPhysicalDeviceVulkan12Features *a = find_next(chain, f.v12.sType);
    const VkPhysicalDeviceVulkan13Features *b = find_next(chain, f.v13.sType);
    const VkPhysicalDeviceVulkan14Features *c = find_next(chain, f.v14.sType);
    if (a) f.v12 = *a;
    if (b) f.v13 = *b;
    if (c) f.v14 = *c;
    f.v12.pNext = f.v13.pNext = f.v14.pNext = NULL;
    const VkPhysicalDeviceTimelineSemaphoreFeatures *timeline = find_next(chain, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES);
    const VkPhysicalDeviceSynchronization2Features *sync = find_next(chain, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES);
    const VkPhysicalDeviceDynamicRenderingFeatures *render = find_next(chain, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES);
    const VkPhysicalDeviceMaintenance6Features *maintenance = find_next(chain, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES);
    if (timeline) f.v12.timelineSemaphore = timeline->timelineSemaphore;
    if (sync) f.v13.synchronization2 = sync->synchronization2;
    if (render) f.v13.dynamicRendering = render->dynamicRendering;
    if (maintenance) f.v14.maintenance6 = maintenance->maintenance6;
    return f;
}
static void send_semaphore(const VkSemaphoreCreateInfo *info, uint32_t count) {
    (void)count;
    const VkSemaphoreTypeCreateInfo *s = find_next(info->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
    if (s) { input(&s->semaphoreType, 4); input(&s->initialValue, 8); }
}
static void send_timeline(const VkSubmitInfo *infos, uint32_t count) {
    for (uint32_t i=0; i<count; ++i) {
        const VkTimelineSemaphoreSubmitInfo *s = find_next(infos[i].pNext, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
        if (!s) continue;
        input(&i, 4);
        input(&s->waitSemaphoreValueCount, 4);
        input(&s->signalSemaphoreValueCount, 4);
        if (s->waitSemaphoreValueCount) input(s->pWaitSemaphoreValues, checked_size(s->waitSemaphoreValueCount, 8));
        if (s->signalSemaphoreValueCount) input(s->pSignalSemaphoreValues, checked_size(s->signalSemaphoreValueCount, 8));
    }
}
static void send_rendering(const VkGraphicsPipelineCreateInfo *infos, uint32_t count) {
    for (uint32_t i=0; i<count; ++i) {
        const VkPipelineRenderingCreateInfo *r = infos[i].renderPass ? NULL :
            find_next(infos[i].pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
        if (!present(r != NULL)) continue;
        input(&r->viewMask, 4);
        input(&r->depthAttachmentFormat, 4);
        input(&r->stencilAttachmentFormat, 4);
        input(&r->colorAttachmentCount, 4);
        if (r->colorAttachmentCount) input(r->pColorAttachmentFormats, checked_size(r->colorAttachmentCount, 4));
    }
}
