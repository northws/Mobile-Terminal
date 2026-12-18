/* Explicit opt-in precedes vkCreateInstance. Never upgrade an existing 1.1 stream. */
static bool desktop_api, maintenance2_api;
static void negotiate_api(void) {
    check_end();
    uint32_t version = 0;
    PFN_vkEnumerateInstanceVersion enumerate = (PFN_vkEnumerateInstanceVersion)
        (turnip ? turnip : vkGetInstanceProcAddr)(NULL, "vkEnumerateInstanceVersion");
    if ((!active_instance || active_api == VK_API_VERSION_1_4) && enumerate &&
        enumerate(&version) == VK_SUCCESS && version >= VK_API_VERSION_1_4) {
        active_api = VK_API_VERSION_1_4;
    }
    /* The original 1.4 client compares the entire word with >= 1.4. */
    uint32_t reply = active_api;
    if (active_api == VK_API_VERSION_1_4) reply |= UML_RESOURCE_BIT | UML_COPY_BIT | UML_EXT_API | UML_TIMELINE_API | UML_SHADER_API | UML_RESOLVE_API | UML_INTEROP_API | UML_DESKTOP_API | UML_MAINT2_API;
    output(&reply, sizeof(reply));
}
static bool copy_aware, shader_aware, resolve_aware;
static bool hardware_addresses(const VkPhysicalDeviceProperties *props) {
#ifdef __ANDROID__
    return copy_aware && props->vendorID == 0x5143 && props->deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
#else
    (void)props;
    return false;
#endif
}
static void query14(uint32_t op) {
    if (active_api < VK_API_VERSION_1_4) fail();
    uint64_t id;
    input(&id, 8);
    check_end();
    VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(id, T_VkPhysicalDevice)->handle;
    VkPhysicalDeviceProperties base;
    DRIVER(vkGetPhysicalDeviceProperties)(gpu, &base);
    if (op == FEATURES_14) {
        struct feature14 f = empty_features14();
        f.v12.pNext = &f.v13;
        f.v13.pNext = &f.v14;
        VkPhysicalDeviceFeatures2 info = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext=&f.v12};
        if (base.apiVersion >= VK_API_VERSION_1_4) DRIVER(vkGetPhysicalDeviceFeatures2)(gpu, &info);
        struct feature14 supported = filter_features14(&f);
        if (!hardware_addresses(&base)) {
            supported.v12.bufferDeviceAddress = VK_FALSE;
            supported.v12.bufferDeviceAddressCaptureReplay = VK_FALSE;
        }
        /* An older guest validates the returned aggregate against its own
         * allowlist on vkCreateDevice. Hide newer bits until negotiated. */
        if (!maintenance2_api) supported.v12.samplerMirrorClampToEdge = VK_FALSE;
        if (!desktop_api) {
            supported.v12.imagelessFramebuffer = VK_FALSE;
            supported.v14.rectangularLines = supported.v14.bresenhamLines = supported.v14.smoothLines = VK_FALSE;
            supported.v14.stippledRectangularLines = supported.v14.stippledBresenhamLines = VK_FALSE;
            supported.v14.stippledSmoothLines = supported.v14.vertexAttributeInstanceRateDivisor = VK_FALSE;
            supported.v14.vertexAttributeInstanceRateZeroDivisor = VK_FALSE;
        }
        if (!shader_aware) supported.v13.pipelineCreationCacheControl = VK_FALSE;
        if (!interop_api) {
            supported.v12.shaderOutputViewportIndex = VK_FALSE;
            supported.v12.shaderOutputLayer = VK_FALSE;
            supported.v12.separateDepthStencilLayouts = VK_FALSE;
            supported.v13.inlineUniformBlock = VK_FALSE;
            supported.v13.descriptorBindingInlineUniformBlockUpdateAfterBind = VK_FALSE;
        }
        if (!copy_aware) {
            supported.v14.hostImageCopy = VK_FALSE;
            if (!recycle) {
                supported.v13.privateData = VK_FALSE;
                supported.v13.maintenance4 = VK_FALSE;
            }
        }
        output(&supported, sizeof(supported));
    } else {
        struct property14 p = {.v12.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES,
            .v13.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES,
            .v14.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_PROPERTIES};
        p.v12.pNext = &p.v13;
        p.v13.pNext = &p.v14;
        VkPhysicalDeviceProperties2 info = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext=&p.v12};
        if (base.apiVersion >= VK_API_VERSION_1_4) DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &info);
        VkImageLayout src[128] = {0}, dst[128] = {0};
        if (copy_aware && base.apiVersion >= VK_API_VERSION_1_4) {
            if (p.v14.copySrcLayoutCount > 128 || p.v14.copyDstLayoutCount > 128) fail();
            p.v14.pCopySrcLayouts = src;
            p.v14.pCopyDstLayouts = dst;
            DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &info);
        } else p.v14.copySrcLayoutCount = p.v14.copyDstLayoutCount = 0;
        p.v12.pNext = p.v13.pNext = p.v14.pNext = NULL;
        p.v14.pCopySrcLayouts = p.v14.pCopyDstLayouts = NULL;
        output(&p, sizeof(p));
        if (p.v14.copySrcLayoutCount) output(src, p.v14.copySrcLayoutCount*sizeof(*src));
        if (p.v14.copyDstLayoutCount) output(dst, p.v14.copyDstLayoutCount*sizeof(*dst));
    }
}
static void receive_features14(VkDeviceCreateInfo *ci) {
    struct feature14 *f = alloc_zero(sizeof(*f));
    struct feature14 raw;
    input(&raw, sizeof(raw));
    *f = filter_features14(&raw);
    if (!maintenance2_api && f->v12.samplerMirrorClampToEdge) fail();
    if (!desktop_api && f->v12.imagelessFramebuffer) fail();
    if (!interop_api && (f->v13.inlineUniformBlock || f->v13.descriptorBindingInlineUniformBlockUpdateAfterBind ||
        f->v12.shaderOutputViewportIndex || f->v12.shaderOutputLayer || f->v12.separateDepthStencilLayouts)) fail();
    f->v12.pNext = &f->v13;
    f->v13.pNext = &f->v14;
    f->v14.pNext = (void *)ci->pNext;
    ci->pNext = &f->v12;
}
static void receive_semaphore(VkSemaphoreCreateInfo *info, uint32_t count) {
    (void)count;
    if (incoming.pos == incoming.len) return;
    VkSemaphoreTypeCreateInfo *s = alloc_zero(sizeof(*s));
    s->sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    input(&s->semaphoreType, 4);
    input(&s->initialValue, 8);
    if ((unsigned)s->semaphoreType > 1) fail();
    info->pNext = s;
}
static void receive_timeline(VkSubmitInfo *infos, uint32_t count) {
    while (incoming.pos != incoming.len) {
        uint32_t i;
        input(&i, 4);
        if (i >= count || infos[i].pNext) fail();
        VkTimelineSemaphoreSubmitInfo *s = alloc_zero(sizeof(*s));
        s->sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
        input(&s->waitSemaphoreValueCount, 4);
        input(&s->signalSemaphoreValueCount, 4);
        if ((s->waitSemaphoreValueCount && s->waitSemaphoreValueCount != infos[i].waitSemaphoreCount) ||
            (s->signalSemaphoreValueCount && s->signalSemaphoreValueCount != infos[i].signalSemaphoreCount)) fail();
        if (s->waitSemaphoreValueCount) s->pWaitSemaphoreValues = pull(checked_size(s->waitSemaphoreValueCount, 8));
        if (s->signalSemaphoreValueCount) s->pSignalSemaphoreValues = pull(checked_size(s->signalSemaphoreValueCount, 8));
        infos[i].pNext = s;
    }
}
static void receive_rendering(VkGraphicsPipelineCreateInfo *infos, uint32_t count) {
    for (uint32_t i=0; i<count; ++i) {
        if (!present(false)) continue;
        if (infos[i].renderPass) fail();
        VkPipelineRenderingCreateInfo *r = alloc_zero(sizeof(*r));
        r->sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        input(&r->viewMask, 4);
        input(&r->depthAttachmentFormat, 4);
        input(&r->stencilAttachmentFormat, 4);
        input(&r->colorAttachmentCount, 4);
        if (r->colorAttachmentCount) r->pColorAttachmentFormats = pull(checked_size(r->colorAttachmentCount, 4));
        infos[i].pNext = r;
    }
}
static void receive_binding_flags(VkDescriptorSetLayoutCreateInfo *info, uint32_t count) {
    if (incoming.pos == incoming.len) return;
    (void)count;
    uint32_t n;
    input(&n, 4);
    if (!n) return;
    if (n != info->bindingCount || !info->pBindings) fail();
    VkDescriptorSetLayoutBindingFlagsCreateInfo *flags = alloc_zero(sizeof(*flags));
    flags->sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flags->bindingCount = n;
    flags->pBindingFlags = pull(checked_size(n, 4));
    info->pNext = flags;
}
static void receive_descriptor_counts(VkDescriptorSetAllocateInfo *info, uint32_t count) {
    if (incoming.pos == incoming.len) return;
    (void)count;
    if (!info->descriptorSetCount || !info->pSetLayouts) fail();
    VkDescriptorSetVariableDescriptorCountAllocateInfo *counts = alloc_zero(sizeof(*counts));
    counts->sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
    counts->descriptorSetCount = info->descriptorSetCount;
    counts->pDescriptorCounts = pull(checked_size(info->descriptorSetCount, 4));
    info->pNext = counts;
}
static void receive_inline_pool(VkDescriptorPoolCreateInfo *ci) {
    if (incoming.pos == incoming.len) return;
    VkDescriptorPoolInlineUniformBlockCreateInfo *pool = alloc_zero(sizeof(*pool));
    pool->sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_INLINE_UNIFORM_BLOCK_CREATE_INFO;
    input(&pool->maxInlineUniformBlockBindings,4);
    ci->pNext = pool;
}
static void receive_inline_write(VkWriteDescriptorSet *write) {
    if (write->descriptorType != VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK) return;
    if (!interop_api || !write->descriptorCount || ((write->descriptorCount | write->dstArrayElement) & 3)) fail();
    VkWriteDescriptorSetInlineUniformBlock *block = alloc_zero(sizeof(*block));
    block->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK;
    block->dataSize = write->descriptorCount;
    block->pData = pull(block->dataSize);
    write->pNext = block;
}
static void receive_inheritance(VkCommandBufferBeginInfo *begin) {
    if (incoming.pos == incoming.len) return;
    if (!begin->pInheritanceInfo || !(begin->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) ||
        begin->pInheritanceInfo->renderPass) fail();
    VkCommandBufferInheritanceRenderingInfo *info = alloc_zero(sizeof(*info));
    info->sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
    input(&info->flags,4);
    input(&info->viewMask,4);
    input(&info->depthAttachmentFormat,4);
    input(&info->stencilAttachmentFormat,4);
    input(&info->rasterizationSamples,4);
    input(&info->colorAttachmentCount,4);
    if (info->colorAttachmentCount) info->pColorAttachmentFormats = pull(checked_size(info->colorAttachmentCount,4));
    ((VkCommandBufferInheritanceInfo *)begin->pInheritanceInfo)->pNext = info;
}
