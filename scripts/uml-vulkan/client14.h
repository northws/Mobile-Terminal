/* Old disks never send NEGOTIATE_API. Only the opt-in profile can select 1.4. */
static uint32_t guest_api(void) {
    const char *profile = getenv("UML_VK_API");
    return profile && !strcmp(profile, "1.4") ? VK_API_VERSION_1_4 : VK_API_VERSION_1_1;
}
static bool external_api, timeline_api, shader_api;
static bool negotiate_api(void) {
    uint32_t version;
    call_host(NEGOTIATE_API);
    output(&version, sizeof(version));
    /* Do not dispatch new opcodes into a pre-resource renderer. */
    if (!(version & UML_COPY_BIT) || (version & ~(UML_RESOURCE_BIT | UML_COPY_BIT | UML_EXT_API | UML_TIMELINE_API | UML_SHADER_API | UML_RESOLVE_API | UML_INTEROP_API | UML_DESKTOP_API | UML_MAINT2_API)) < VK_API_VERSION_1_4) return false;
    timeline_api = (version & UML_TIMELINE_API) != 0;
    external_api = (version & UML_EXT_API) != 0;
    shader_api = (version & UML_SHADER_API) != 0;
    resolve_api = (version & UML_RESOLVE_API) != 0;
    desktop_api = shader_api && (version & UML_DESKTOP_API) != 0;
    maintenance2_api = desktop_api && (version & UML_MAINT2_API) != 0;
    interop_api = shader_api && (version & UML_INTEROP_API) != 0;
    if (shader_api) input(&(uint32_t){UML_SHADER_API | (version & (UML_RESOLVE_API | UML_INTEROP_API | UML_DESKTOP_API | UML_MAINT2_API))},4);
    call_host(COPY_CAPS);
    check_end();
    return true;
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
static bool protected_requested(const void *chain) {
    const VkPhysicalDeviceVulkan11Features *all = find_next(chain,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    const VkPhysicalDeviceProtectedMemoryFeatures *pm = find_next(chain,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES);
    return (all && all->protectedMemory) || (pm && pm->protectedMemory);
}
static void unpack_promoted(struct feature14 *f, const void *chain);
static void fill_chain(void *chain, const void *value, size_t bytes);
static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec;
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
    unpack_promoted(&f, chain);
    return f;
}
static void send_semaphore(const VkSemaphoreCreateInfo *info, uint32_t count) {
    (void)count;
    const VkSemaphoreTypeCreateInfo *s = find_next(info->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
    if (s) { input(&s->semaphoreType, 4); input(&s->initialValue, 8); }
    const VkExportSemaphoreCreateInfo *ex = find_next(info->pNext,VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO);
    if (timeline_api && ex && ex->handleTypes) {
        /* Legacy streams always put the payload type before export flags. */
        if (!s) { input(&(uint32_t){VK_SEMAPHORE_TYPE_BINARY},4); input(&(uint64_t){0},8); }
        input(&ex->handleTypes,4);
    }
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
static void send_binding_flags(const VkDescriptorSetLayoutCreateInfo *info, uint32_t count) {
    (void)count;
    const VkDescriptorSetLayoutBindingFlagsCreateInfo *flags = find_next(info->pNext,
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    uint32_t n = flags ? flags->bindingCount : 0;
    input(&n, 4);
    if (!n) return;
    if (n != info->bindingCount || !flags->pBindingFlags) fail();
    input(flags->pBindingFlags, checked_size(n, 4));
}
static void send_descriptor_counts(const VkDescriptorSetAllocateInfo *info, uint32_t count) {
    (void)count;
    const VkDescriptorSetVariableDescriptorCountAllocateInfo *counts = find_next(info->pNext,
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO);
    if (!counts || !counts->descriptorSetCount) return;
    if (counts->descriptorSetCount != info->descriptorSetCount || !counts->pDescriptorCounts) fail();
    input(counts->pDescriptorCounts, checked_size(info->descriptorSetCount, 4));
}
static void send_inline_pool(const VkDescriptorPoolCreateInfo *ci) {
    const VkDescriptorPoolInlineUniformBlockCreateInfo *pool = find_next(ci->pNext,
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_INLINE_UNIFORM_BLOCK_CREATE_INFO);
    if (pool) input(&pool->maxInlineUniformBlockBindings, 4);
}
/* In this descriptor type the count is a byte count, not a handle count. */
static void send_inline_write(const VkWriteDescriptorSet *write, const void *chain) {
    if (write->descriptorType != VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK) return;
    const VkWriteDescriptorSetInlineUniformBlock *block = find_next(chain,
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK);
    if (!interop_api || !block || !block->pData || !block->dataSize ||
        (block->dataSize & 3) || block->dataSize != write->descriptorCount) fail();
    input(block->pData, block->dataSize);
}
static void send_inheritance(const VkCommandBufferBeginInfo *begin) {
    if (!begin->pInheritanceInfo || !(begin->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) ||
        begin->pInheritanceInfo->renderPass) return;
    const VkCommandBufferInheritanceRenderingInfo *info = find_next(begin->pInheritanceInfo->pNext,
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO);
    if (!info) return;
    input(&info->flags,4);
    input(&info->viewMask,4);
    input(&info->depthAttachmentFormat,4);
    input(&info->stencilAttachmentFormat,4);
    input(&info->rasterizationSamples,4);
    input(&info->colorAttachmentCount,4);
    if (info->colorAttachmentCount) input(info->pColorAttachmentFormats,checked_size(info->colorAttachmentCount,4));
}
