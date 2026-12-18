/* Vulkan 1.1 queries use fixed allow-listed chains. Output never contains
 * native pNext links, and every dedicated allocation uses a typed object. */
static void receive_framebuffer(VkFramebufferCreateInfo *ci) {
    if (!(ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT)) return;
    if (!desktop_api || ci->pAttachments || ci->attachmentCount > MAX_OBJECTS) fail();
    VkFramebufferAttachmentsCreateInfo *list = alloc_zero(sizeof(*list));
    list->sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO;
    list->attachmentImageInfoCount = ci->attachmentCount;
    VkFramebufferAttachmentImageInfo *items = alloc_zero(checked_size(ci->attachmentCount,sizeof(*items)));
    list->pAttachmentImageInfos = items;
    for (uint32_t i=0; i<ci->attachmentCount; ++i) {
        uint32_t a[6];
        input(a,sizeof(a));
        items[i] = (VkFramebufferAttachmentImageInfo){.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO,
            .flags=a[0],.usage=a[1],.width=a[2],.height=a[3],.layerCount=a[4],.viewFormatCount=a[5]};
        if (a[5]) items[i].pViewFormats = pull(checked_size(a[5],sizeof(VkFormat)));
    }
    ci->pNext = list;
}
static void receive_begin_views(VkRenderPassBeginInfo *begin) {
    if (incoming.pos == incoming.len) return;
    if (!desktop_api) fail();
    VkRenderPassAttachmentBeginInfo *views = alloc_zero(sizeof(*views));
    views->sType = VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO;
    input(&views->attachmentCount,4);
    if (!views->attachmentCount || views->attachmentCount > MAX_OBJECTS) fail();
    VkImageView *handles = pull(checked_size(views->attachmentCount,sizeof(*handles)));
    objects(handles,views->attachmentCount,T_VkImageView,false);
    views->pAttachments = handles;
    begin->pNext = views;
}
static void receive_formats(const void **chain, VkImageFormatListCreateInfo *list) {
    if (incoming.pos == incoming.len) return;
    list->sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
    input(&list->viewFormatCount, 4);
    list->pViewFormats = pull(checked_size(list->viewFormatCount, sizeof(VkFormat)));
    *chain = list;
}
static void image_format_2(void) {
    uintptr_t id;
    input(&id, 8);
    VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(id, T_VkPhysicalDevice)->handle;
    VkPhysicalDeviceImageFormatInfo2 info;
    input(&info, sizeof(info));
    if (info.pNext || info.sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2) fail();
    VkImageFormatListCreateInfo list = {0};
    receive_formats(&info.pNext, &list);
    check_end();
    VkSamplerYcbcrConversionImageFormatProperties y = {.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 props = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, .pNext = &y};
    VkResult r = DRIVER(vkGetPhysicalDeviceImageFormatProperties2)(gpu, &info, &props);
    output(&r, sizeof(r));
    if (!r) { output(&props.imageFormatProperties, sizeof(props.imageFormatProperties)); output(&y, sizeof(y)); }
}
static void receive_stencil(VkRenderPassCreateInfo2 *ci, uint32_t kind) {
    uint32_t i,j;
    input(&i,4);
    if (kind == STENCIL_DESCRIPTION) {
        if (i >= ci->attachmentCount || !ci->pAttachments || ci->pAttachments[i].pNext) fail();
        VkAttachmentDescriptionStencilLayout *d = alloc_zero(sizeof(*d));
        d->sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT;
        input(&d->stencilInitialLayout,4);
        input(&d->stencilFinalLayout,4);
        ((VkAttachmentDescription2 *)ci->pAttachments)[i].pNext = d;
        return;
    }
    if (i >= ci->subpassCount || !ci->pSubpasses) fail();
    const VkSubpassDescription2 *sub = ci->pSubpasses+i;
    const VkAttachmentReference2 *ref = NULL;
    input(&j,4);
    if (kind == STENCIL_INPUT && j < sub->inputAttachmentCount && sub->pInputAttachments) ref = sub->pInputAttachments+j;
    if (kind == STENCIL_DEPTH && !j) ref = sub->pDepthStencilAttachment;
    if (kind == STENCIL_RESOLVE && !j && sub->pNext)
        ref = ((const VkSubpassDescriptionDepthStencilResolve *)sub->pNext)->pDepthStencilResolveAttachment;
    if (!ref || ref->pNext) fail();
    VkAttachmentReferenceStencilLayout *layout = alloc_zero(sizeof(*layout));
    layout->sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT;
    input(&layout->stencilLayout,4);
    ((VkAttachmentReference2 *)ref)->pNext = layout;
}
static void receive_resolves(VkRenderPassCreateInfo2 *ci) {
    while (incoming.pos != incoming.len) {
        uint32_t i;
        input(&i,4);
        if (interop_api && i >= STENCIL_RESOLVE) { receive_stencil(ci,i); continue; }
        if (!resolve_aware || i>=ci->subpassCount || !ci->pSubpasses || ci->pSubpasses[i].pNext) fail();
        VkSubpassDescriptionDepthStencilResolve *resolve = alloc_zero(sizeof(*resolve));
        resolve->sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE;
        input(&resolve->depthResolveMode,4);
        input(&resolve->stencilResolveMode,4);
        if (present(false)) {
            VkAttachmentReference2 *ref = alloc_zero(sizeof(*ref));
            ref->sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2;
            input(&ref->attachment,4);
            input(&ref->layout,4);
            input(&ref->aspectMask,4);
            if (ref->attachment != VK_ATTACHMENT_UNUSED && ref->attachment>=ci->attachmentCount) fail();
            resolve->pDepthStencilResolveAttachment = ref;
        }
        ((VkSubpassDescription2 *)ci->pSubpasses)[i].pNext = resolve;
    }
}
static void receive_view_usage(VkImageViewCreateInfo *ci) {
    if (!maintenance2_api || !present(false)) return;
    VkImageViewUsageCreateInfo *usage = alloc_zero(sizeof(*usage));
    usage->sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO;
    input(&usage->usage, sizeof(usage->usage));
    if (!usage->usage) fail();
    ci->pNext = usage;
}
static void receive_multiview(VkRenderPassCreateInfo *ci, VkRenderPassMultiviewCreateInfo *views) {
    if (maintenance2_api && present(false)) {
        VkRenderPassInputAttachmentAspectCreateInfo *a = alloc_zero(sizeof(*a));
        a->sType = VK_STRUCTURE_TYPE_RENDER_PASS_INPUT_ATTACHMENT_ASPECT_CREATE_INFO;
        input(&a->aspectReferenceCount,4);
        if (!a->aspectReferenceCount || a->aspectReferenceCount > MAX_OBJECTS) fail();
        a->pAspectReferences = pull(checked_size(a->aspectReferenceCount, sizeof(VkInputAttachmentAspectReference)));
        for (uint32_t i=0; i<a->aspectReferenceCount; ++i) {
            const VkInputAttachmentAspectReference *ref = a->pAspectReferences+i;
            if (ref->subpass >= ci->subpassCount || ref->inputAttachmentIndex >= ci->pSubpasses[ref->subpass].inputAttachmentCount) fail();
        }
        ci->pNext = a;
    }
    if (incoming.pos == incoming.len) return;
    uint32_t counts[3];
    input(counts, sizeof(counts));
    if ((counts[0] && counts[0] != ci->subpassCount) || (counts[1] && counts[1] != ci->dependencyCount)) fail();
    views->sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO;
    views->subpassCount = counts[0];
    views->dependencyCount = counts[1];
    views->correlationMaskCount = counts[2];
    if (counts[0]) views->pViewMasks = pull(checked_size(counts[0], 4));
    if (counts[1]) views->pViewOffsets = pull(checked_size(counts[1], 4));
    if (counts[2]) views->pCorrelationMasks = pull(checked_size(counts[2], 4));
    views->pNext = ci->pNext;
    ci->pNext = views;
}
static void receive_border(VkSamplerCreateInfo *ci) {
    if (!desktop_api || !present(false)) return;
    VkSamplerCustomBorderColorCreateInfoEXT *color = alloc_zero(sizeof(*color));
    color->sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT;
    input(&color->customBorderColor,sizeof(color->customBorderColor));
    input(&color->format,4);
    ci->pNext = color;
}
static void receive_raster(VkGraphicsPipelineCreateInfo *ci, uint32_t count) {
    if (desktop_api) {
        for (uint32_t i=0; i<count; ++i) {
            VkPipelineRasterizationStateCreateInfo *r = (void *)ci[i].pRasterizationState;
            if (present(false)) {
                if (!r) fail();
                VkPipelineRasterizationProvokingVertexStateCreateInfoEXT *pv = alloc_zero(sizeof(*pv));
                pv->sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT;
                input(&pv->provokingVertexMode,4);
                if ((unsigned)pv->provokingVertexMode > 1) fail();
                r->pNext = pv;
            }
            if (present(false)) {
                if (!r) fail();
                VkPipelineRasterizationDepthClipStateCreateInfoEXT *clip = alloc_zero(sizeof(*clip));
                clip->sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT;
                input(&clip->depthClipEnable,4);
                clip->pNext = r->pNext;
                r->pNext = clip;
            }
            if (present(false)) {
                if (!r) fail();
                uint32_t state[4];
                input(state,sizeof(state));
                VkPipelineRasterizationLineStateCreateInfo *line = alloc_zero(sizeof(*line));
                line->sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO;
                line->lineRasterizationMode = state[0];
                line->stippledLineEnable = state[1];
                line->lineStippleFactor = state[2];
                line->lineStipplePattern = state[3];
                line->pNext = r->pNext;
                r->pNext = line;
            }
            if (maintenance2_api && present(false)) {
                if (!r) fail();
                VkPipelineRasterizationStateStreamCreateInfoEXT *stream_info = alloc_zero(sizeof(*stream_info));
                stream_info->sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_STREAM_CREATE_INFO_EXT;
                input(&stream_info->rasterizationStream,4);
                stream_info->pNext = r->pNext;
                r->pNext = stream_info;
            }
            if (maintenance2_api && present(false)) {
                if (!ci[i].pTessellationState) fail();
                VkPipelineTessellationDomainOriginStateCreateInfo *origin = alloc_zero(sizeof(*origin));
                origin->sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_DOMAIN_ORIGIN_STATE_CREATE_INFO;
                input(&origin->domainOrigin,4);
                if ((unsigned)origin->domainOrigin > VK_TESSELLATION_DOMAIN_ORIGIN_LOWER_LEFT) fail();
                ((VkPipelineTessellationStateCreateInfo *)ci[i].pTessellationState)->pNext = origin;
            }
            if (present(false)) {
                if (!ci[i].pVertexInputState) fail();
                VkPipelineVertexInputDivisorStateCreateInfo *div = alloc_zero(sizeof(*div));
                div->sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO;
                input(&div->vertexBindingDivisorCount,4);
                if (div->vertexBindingDivisorCount > ci[i].pVertexInputState->vertexBindingDescriptionCount) fail();
                div->pVertexBindingDivisors = pull(checked_size(div->vertexBindingDivisorCount,sizeof(*div->pVertexBindingDivisors)));
                ((VkPipelineVertexInputStateCreateInfo *)ci[i].pVertexInputState)->pNext = div;
            }
        }
        return;
    }
    while (incoming.pos != incoming.len) {
        uint32_t i;
        input(&i, 4);
        if (i >= count || !ci[i].pRasterizationState || ci[i].pRasterizationState->pNext) fail();
        VkPipelineRasterizationProvokingVertexStateCreateInfoEXT *pv = alloc_zero(sizeof(*pv));
        pv->sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT;
        input(&pv->provokingVertexMode, 4);
        if ((unsigned)pv->provokingVertexMode > 1) fail();
        ((VkPipelineRasterizationStateCreateInfo *)ci[i].pRasterizationState)->pNext = pv;
    }
}
struct driver_extensions {
    bool external, external_sem, external_fence;
    VkPhysicalDeviceProvokingVertexFeaturesEXT pv;
    VkPhysicalDeviceShaderReplicatedCompositesFeaturesEXT replicated;
    VkPhysicalDeviceNestedCommandBufferFeaturesEXT nested;
    VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT unused;
    const char *names[9];
    struct desktop_caps gl;
};
static void enable_shader_features(struct driver_extensions *ext, VkDeviceCreateInfo *ci, struct shader_features *chain, struct features_11 *extra) {
    if (incoming.pos == incoming.len) return; /* Existing guest. */
    uint32_t bits;
    input(&bits, sizeof(bits));
    if (bits & ~(32767u | UML_EXT_MEMORY | UML_EXT_SEMAPHORE | UML_EXT_FENCE | UML_REPLICATED_EXT | UML_REPLICATED_FEATURE |
                 UML_NESTED_EXT | UML_NESTED_FEATURES | UML_UNUSED_EXT | UML_UNUSED_FEATURE)) fail();
    ext->external_fence = !!(bits & UML_EXT_FENCE);
    ext->external_sem = !!(bits & UML_EXT_SEMAPHORE);
    ext->external = !!(bits & UML_EXT_MEMORY);
    if (bits & FORMAT_LIST) ext->names[ci->enabledExtensionCount++] = VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME;
    if (bits & PROVOKING) {
        ext->names[ci->enabledExtensionCount++] = VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME;
        ext->pv.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT;
        ext->pv.provokingVertexLast = !!(bits & LAST_VERTEX);
        ext->pv.transformFeedbackPreservesProvokingVertex = !!(bits & XFB_PRESERVE);
        extra->views.pNext = &ext->pv;
    }
    if ((bits & UML_REPLICATED_FEATURE) && !(bits & UML_REPLICATED_EXT)) fail();
    if (bits & UML_REPLICATED_EXT) {
        if (!shader_aware) fail();
        ext->names[ci->enabledExtensionCount++] = VK_EXT_SHADER_REPLICATED_COMPOSITES_EXTENSION_NAME;
        ext->replicated.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_REPLICATED_COMPOSITES_FEATURES_EXT;
        ext->replicated.shaderReplicatedComposites = !!(bits & UML_REPLICATED_FEATURE);
        ext->replicated.pNext = extra->views.pNext;
        extra->views.pNext = &ext->replicated;
    }
    if ((bits & UML_NESTED_FEATURES) && !(bits & UML_NESTED_EXT)) fail();
    if (bits & UML_NESTED_EXT) {
        if (!interop_api) fail();
        ext->names[ci->enabledExtensionCount++] = VK_EXT_NESTED_COMMAND_BUFFER_EXTENSION_NAME;
        ext->nested.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NESTED_COMMAND_BUFFER_FEATURES_EXT;
        ext->nested.nestedCommandBuffer = !!(bits & UML_NESTED);
        ext->nested.nestedCommandBufferRendering = !!(bits & UML_NESTED_RENDER);
        ext->nested.nestedCommandBufferSimultaneousUse = !!(bits & UML_NESTED_SIMULTANEOUS);
        ext->nested.pNext = extra->views.pNext;
        extra->views.pNext = &ext->nested;
    }
    if ((bits & UML_UNUSED_FEATURE) && !(bits & UML_UNUSED_EXT)) fail();
    if (bits & UML_UNUSED_EXT) {
        if (!interop_api) fail();
        ext->names[ci->enabledExtensionCount++] = VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME;
        ext->unused.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT;
        ext->unused.dynamicRenderingUnusedAttachments = !!(bits & UML_UNUSED_FEATURE);
        ext->unused.pNext = extra->views.pNext;
        extra->views.pNext = &ext->unused;
    }
    if (ci->enabledExtensionCount) ci->ppEnabledExtensionNames = ext->names;
    extra->ycbcr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES;
    extra->ycbcr.samplerYcbcrConversion = (bits >> 6) & 1;
    extra->draw.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
    extra->draw.shaderDrawParameters = (bits >> 7) & 1;
    extra->views.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES;
    extra->views.multiview = (bits >> 8) & 1;
    extra->views.multiviewGeometryShader = (bits >> 9) & 1;
    extra->views.multiviewTessellationShader = (bits >> 10) & 1;
    chain->pointers.pNext = &extra->ycbcr;
    extra->ycbcr.pNext = &extra->draw;
    extra->draw.pNext = &extra->views;
    chain->storage.storageBuffer16BitAccess = bits & 1;
    chain->storage.uniformAndStorageBuffer16BitAccess = (bits >> 1) & 1;
    chain->storage.storagePushConstant16 = (bits >> 2) & 1;
    chain->storage.storageInputOutput16 = (bits >> 3) & 1;
    chain->pointers.variablePointersStorageBuffer = (bits >> 4) & 1;
    chain->pointers.variablePointers = (bits >> 5) & 1;
    chain->storage.pNext = &chain->pointers;
    ci->pNext = &chain->storage;
    if (active_api >= VK_API_VERSION_1_2) receive_features14(ci);
    if (desktop_api) {
        struct desktop_request req;
        input(&req,sizeof(req));
        if (req.extensions & ~(GL_XFB|GL_COND|GL_CLIP|GL_BORDER|GL_STREAMS)) fail();
        if ((req.extensions & GL_STREAMS) && (!maintenance2_api || !(req.extensions & GL_XFB))) fail();
        /* Append only known names, never take guest strings as driver names. */
#define ENABLE_GL(bit, name, member, stype) do { \
    if (req.extensions & (bit)) { \
        if (ci->enabledExtensionCount >= sizeof(ext->names)/sizeof(*ext->names)) fail(); \
        ext->names[ci->enabledExtensionCount++] = VK_EXT_##name##_EXTENSION_NAME; \
        ext->gl.member.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##stype##_FEATURES_EXT; \
        ext->gl.member.pNext = extra->views.pNext; extra->views.pNext = &ext->gl.member; \
    } \
} while (0)
        ENABLE_GL(GL_XFB, TRANSFORM_FEEDBACK, xfb, TRANSFORM_FEEDBACK);
        ENABLE_GL(GL_COND, CONDITIONAL_RENDERING, conditional, CONDITIONAL_RENDERING);
        ENABLE_GL(GL_CLIP, DEPTH_CLIP_ENABLE, clip, DEPTH_CLIP_ENABLE);
        ENABLE_GL(GL_BORDER, CUSTOM_BORDER_COLOR, border, CUSTOM_BORDER_COLOR);
#undef ENABLE_GL
        ext->gl.xfb.transformFeedback = !!req.feedback;
        ext->gl.xfb.geometryStreams = !!(req.extensions & GL_STREAMS);
        ext->gl.conditional.conditionalRendering = !!req.conditional;
        ext->gl.clip.depthClipEnable = !!req.clip;
        ext->gl.border.customBorderColors = !!req.border;
        ext->gl.border.customBorderColorWithoutFormat = !!req.untyped;
        if (ci->enabledExtensionCount) ci->ppEnabledExtensionNames = ext->names;
    }
}
static void query_11(void) {
    struct query_request q;
    input(&q, sizeof(q));
    check_end();
    if (q.type == QUERY_DESKTOP) {
        if (!desktop_api) fail();
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id,T_VkPhysicalDevice)->handle;
        VkExtensionProperties list[512];
        uint32_t count = 512;
        struct desktop_caps c = {0};
        VkResult result = DRIVER(vkEnumerateDeviceExtensionProperties)(gpu,NULL,&count,list);
        if (result != VK_SUCCESS && result != VK_INCOMPLETE) count = 0;
        for (uint32_t i=0; i<count; ++i) {
            const char *name = list[i].extensionName;
            if (!strcmp(name,VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME)) c.extensions |= GL_XFB;
            if (!strcmp(name,VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME)) c.extensions |= GL_COND;
            if (!strcmp(name,VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME)) c.extensions |= GL_CLIP;
            if (!strcmp(name,VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME)) c.extensions |= GL_BORDER;
            if (!strcmp(name,VK_EXT_LINE_RASTERIZATION_EXTENSION_NAME)) c.extensions |= GL_LINES;
            if (!strcmp(name,VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME) && list[i].specVersion >= 3) c.extensions |= GL_DIVISOR;
        }
        VkPhysicalDeviceFeatures2 f = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        VkPhysicalDeviceProperties2 p = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
#define CHAIN_GL(base,bit,field,type) do { \
    c.field.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##type##_EXT; \
    if (c.extensions & (bit)) { c.field.pNext = base.pNext; base.pNext = &c.field; } \
} while (0)
        VkPhysicalDeviceVulkan12Features promoted = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        if (maintenance2_api) f.pNext = &promoted;
        CHAIN_GL(f,GL_XFB,xfb,TRANSFORM_FEEDBACK_FEATURES);
        CHAIN_GL(f,GL_COND,conditional,CONDITIONAL_RENDERING_FEATURES);
        CHAIN_GL(f,GL_CLIP,clip,DEPTH_CLIP_ENABLE_FEATURES);
        CHAIN_GL(f,GL_BORDER,border,CUSTOM_BORDER_COLOR_FEATURES);
        CHAIN_GL(p,GL_BORDER,colors,CUSTOM_BORDER_COLOR_PROPERTIES);
        CHAIN_GL(p,GL_XFB,limits,TRANSFORM_FEEDBACK_PROPERTIES);
        CHAIN_GL(p,GL_DIVISOR,divisor,VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES);
#undef CHAIN_GL
        DRIVER(vkGetPhysicalDeviceFeatures2)(gpu,&f);
        DRIVER(vkGetPhysicalDeviceProperties2)(gpu,&p);
        c.xfb.pNext = c.conditional.pNext = c.clip.pNext = c.border.pNext = NULL;
        c.colors.pNext = c.limits.pNext = c.divisor.pNext = NULL;
        c.conditional.inheritedConditionalRendering = VK_FALSE;
        if (promoted.samplerMirrorClampToEdge) c.extensions |= GL_MIRROR;
        if (promoted.drawIndirectCount) c.extensions |= GL_INDIRECT;
        if (!maintenance2_api) c.xfb.geometryStreams = VK_FALSE;
        output(&c,sizeof(c));
        return;
    }
    if (q.type == QUERY_EXTENSIONS || q.type == QUERY_NESTED) {
        if (q.type == QUERY_NESTED && !interop_api) fail();
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        VkExtensionProperties props[512];
        uint32_t count = 512, bits = UML_MAP_SPANS_BIT | UML_MAP_RANGE_BIT | UML_MAP_DELTA_BIT | UML_RESOURCE_BIT;
        VkResult r = DRIVER(vkEnumerateDeviceExtensionProperties)(gpu, NULL, &count, props);
        if (!r || r == VK_INCOMPLETE) for (uint32_t i=0; i<count; ++i) {
            if (interop_api && !strcmp(props[i].extensionName,VK_EXT_NESTED_COMMAND_BUFFER_EXTENSION_NAME)) bits |= UML_NESTED_EXT;
            if (interop_api && !strcmp(props[i].extensionName,VK_EXT_INLINE_UNIFORM_BLOCK_EXTENSION_NAME)) bits |= UML_INLINE_EXT;
            if (interop_api && !strcmp(props[i].extensionName,VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME)) bits |= UML_VIEWPORT_EXT;
            if (interop_api && !strcmp(props[i].extensionName,VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME)) bits |= UML_UNUSED_EXT;
            if (shader_aware && !strcmp(props[i].extensionName,VK_EXT_SHADER_REPLICATED_COMPOSITES_EXTENSION_NAME)) {
                VkPhysicalDeviceShaderReplicatedCompositesFeaturesEXT repl = {
                    .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_REPLICATED_COMPOSITES_FEATURES_EXT};
                VkPhysicalDeviceFeatures2 info = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&repl};
                DRIVER(vkGetPhysicalDeviceFeatures2)(gpu,&info);
                if (repl.shaderReplicatedComposites) bits |= UML_REPLICATED_EXT;
            }
            if (!strcmp(props[i].extensionName, VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME)) bits |= FORMAT_LIST;
            if (!strcmp(props[i].extensionName, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME)) bits |= PROVOKING;
        }
        if (q.type == QUERY_NESTED) {
            struct nested_info nested = {.features.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NESTED_COMMAND_BUFFER_FEATURES_EXT,
                                         .props.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NESTED_COMMAND_BUFFER_PROPERTIES_EXT};
            if (bits & UML_NESTED_EXT) {
                VkPhysicalDeviceFeatures2 f = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&nested.features};
                VkPhysicalDeviceProperties2 p = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&nested.props};
                DRIVER(vkGetPhysicalDeviceFeatures2)(gpu,&f);
                DRIVER(vkGetPhysicalDeviceProperties2)(gpu,&p);
            }
            nested.unused.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT;
            if (bits & UML_UNUSED_EXT) {
                VkPhysicalDeviceFeatures2 f = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&nested.unused};
                DRIVER(vkGetPhysicalDeviceFeatures2)(gpu,&f);
            }
            output(&nested, sizeof(nested));
            return;
        }
        if (!q.object) {
            if (copy_aware && !r) {
                if (external_type(gpu,count,props)) bits |= UML_EXT_MEMORY;
                VkPhysicalDeviceTimelineSemaphoreFeatures timeline={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
                VkPhysicalDeviceFeatures2 f={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&timeline};
                DRIVER(vkGetPhysicalDeviceFeatures2)(gpu,&f);
                if (fence_caps(gpu,count,props).handles) bits |= UML_EXT_FENCE;
                if (timeline.timelineSemaphore || binary_caps(gpu,count,props).handles) bits |= UML_EXT_SEMAPHORE;
            }
            output(&bits, sizeof(bits)); return;
        }
        struct provoking_info pv = {.features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT,
                                    .props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_PROPERTIES_EXT};
        if (bits & PROVOKING) {
            VkPhysicalDeviceFeatures2 f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &pv.features};
            VkPhysicalDeviceProperties2 p = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &pv.props};
            DRIVER(vkGetPhysicalDeviceFeatures2)(gpu, &f);
            DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &p);
        }
        output(&pv, sizeof(pv));
        return;
    }
    if (q.type == QUERY_PROPERTIES_11) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        struct properties_11 p = {.views.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES,
            .clipping.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_POINT_CLIPPING_PROPERTIES};
        p.views.pNext = &p.clipping;
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p.views};
        DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &props);
        p.views.pNext = NULL;
        output(&p, sizeof(p));
        return;
    }
    if (q.type == QUERY_FEATURES || q.type == QUERY_FEATURES_11) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        struct shader_features chain = shader_chain();
        chain.storage.pNext = &chain.pointers;
        struct features_11 extra = {.ycbcr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
            .draw.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES,
            .views.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
        if (q.type == QUERY_FEATURES_11) {
            chain.pointers.pNext = &extra.ycbcr;
            extra.ycbcr.pNext = &extra.draw;
            extra.draw.pNext = &extra.views;
        }
        VkPhysicalDeviceFeatures2 f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &chain.storage};
        DRIVER(vkGetPhysicalDeviceFeatures2)(gpu, &f);
        chain.storage.pNext = NULL;
        output(&f.features, sizeof(f.features));
        chain.pointers.pNext = extra.ycbcr.pNext = extra.draw.pNext = NULL;
        output(&chain, sizeof(chain));
        if (q.type == QUERY_FEATURES_11) output(&extra, sizeof(extra));
        return;
    }
    if (q.type == QUERY_MAINTENANCE_3) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        VkPhysicalDeviceMaintenance3Properties m = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &m};
        DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &props);
        output(&m, sizeof(m));
        return;
    }
    if (q.type == QUERY_PROPERTIES) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        VkPhysicalDeviceSubgroupProperties group = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceIDProperties id = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, .pNext = &group};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &id};
        DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &props);
        group.pNext = id.pNext = NULL;
        limit_properties(&props.properties);
        output(&props.properties, sizeof(props.properties));
        output(&id, sizeof(id));
        output(&group, sizeof(group));
        return;
    }
    VkDevice d = (VkDevice)lookup(q.id, T_VkDevice)->handle;
    VkMemoryDedicatedRequirements dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 req = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dedicated};
    if (q.type == QUERY_BUFFER) {
        VkBufferMemoryRequirementsInfo2 info = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
            .buffer = (VkBuffer)lookup(q.object, T_VkBuffer)->handle};
        DRIVER(vkGetBufferMemoryRequirements2)(d, &info, &req);
    } else if (q.type == QUERY_IMAGE) {
        VkImageMemoryRequirementsInfo2 info = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
            .image = (VkImage)lookup(q.object, T_VkImage)->handle};
        DRIVER(vkGetImageMemoryRequirements2)(d, &info, &req);
    } else fail();
    output(&req.memoryRequirements, sizeof(req.memoryRequirements));
    output(&dedicated, sizeof(dedicated));
}
static void dedicated_allocate(uint32_t op) {
    struct query_request q;
    VkMemoryAllocateInfo alloc;
    input(&q, sizeof(q));
    input(&alloc, sizeof(alloc));
    VkMemoryAllocateFlagsInfo flags = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    VkMemoryOpaqueCaptureAddressAllocateInfo opaque = {.sType=VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO};
    if (op == ADDRESS_ALLOC) {
        input(&flags.flags, 4);
        input(&opaque.opaqueCaptureAddress, 8);
        bool capture = !!(flags.flags & VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT);
        if (flags.flags & ~(VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT | VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT)) fail();
        if (opaque.opaqueCaptureAddress && !capture) fail();
        device_addresses(q.id, capture);
    }
    check_end();
    if (alloc.sType != VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO || alloc.pNext) fail();
    VkDevice d = (VkDevice)lookup(q.id, T_VkDevice)->handle;
    VkMemoryDedicatedAllocateInfo dedicate = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    if (q.type == QUERY_BUFFER) dedicate.buffer = (VkBuffer)lookup(q.object, T_VkBuffer)->handle;
    else if (q.type == QUERY_IMAGE) dedicate.image = (VkImage)lookup(q.object, T_VkImage)->handle;
    else if (op != ADDRESS_ALLOC || q.type || q.object) fail();
    if (q.type) alloc.pNext = &dedicate;
    if (op == ADDRESS_ALLOC) {
        if (opaque.opaqueCaptureAddress) { opaque.pNext = alloc.pNext; alloc.pNext = &opaque; }
        flags.pNext = alloc.pNext;
        alloc.pNext = &flags;
    }
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkResult r = DRIVER(vkAllocateMemory)(d, &alloc, NULL, &memory);
    output(&r, sizeof(r));
    if (!r) {
        output_memory(memory, alloc.allocationSize);
    }
}
