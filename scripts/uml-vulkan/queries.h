/* Compatibility and modern device profiles. No host fds are exposed to Linux clients. */
static VkResult wrap_vkEnumerateInstanceVersion(uint32_t *version) {
    *version = guest_api();
    return VK_SUCCESS;
}
static uint32_t wsi_family(VkPhysicalDevice gpu, const VkDeviceCreateInfo *info) {
    VkQueueFamilyProperties families[32];
    uint32_t n = 32;
    wrap_vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
    for (uint32_t i = 0; i < info->queueCreateInfoCount; ++i) {
        const VkDeviceQueueCreateInfo *q = info->pQueueCreateInfos + i;
        if (!q->flags && q->queueFamilyIndex < n && (families[q->queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            return q->queueFamilyIndex;
    }
    return UINT32_MAX;
}
static void wrap_vkGetDeviceQueue2(VkDevice d, const VkDeviceQueueInfo2 *q, VkQueue *queue) {
    if (q->flags) { *queue = VK_NULL_HANDLE; return; }
    wrap_vkGetDeviceQueue(d, q->queueFamilyIndex, q->queueIndex, queue);
}
static VkResult wrap_vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t *n,
                                                      VkPhysicalDeviceGroupProperties *groups) {
    if (!groups) return wrap_vkEnumeratePhysicalDevices(instance, n, NULL);
    VkPhysicalDevice gpu[32];
    if (*n > 32) *n = 32;
    VkResult result = wrap_vkEnumeratePhysicalDevices(instance, n, gpu);
    if (result == VK_SUCCESS || result == VK_INCOMPLETE) {
        for (uint32_t i = 0; i < *n; ++i) {
            groups[i].physicalDeviceCount = 1;
            groups[i].physicalDevices[0] = gpu[i];
            groups[i].subsetAllocation = VK_FALSE;
        }
    }
    return result;
}
static uint32_t device_features(VkDeviceCreateInfo *ci) {
    const VkBaseInStructure *p = ci->pNext;
    uint32_t bits = 0;
    for (uint32_t i=0; i<ci->enabledExtensionCount; ++i) {
        const char *name = ci->ppEnabledExtensionNames[i];
        if (!strcmp(name, VK_EXT_NESTED_COMMAND_BUFFER_EXTENSION_NAME)) bits |= UML_NESTED_EXT;
        if (!strcmp(name, VK_EXT_INLINE_UNIFORM_BLOCK_EXTENSION_NAME)) bits |= UML_INLINE_EXT;
        if (!strcmp(name, VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME)) bits |= UML_VIEWPORT_EXT;
        if (!strcmp(name, VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME)) bits |= UML_UNUSED_EXT;
        if (!strcmp(name, VK_EXT_SHADER_REPLICATED_COMPOSITES_EXTENSION_NAME)) bits |= UML_REPLICATED_EXT;
        if (!strcmp(name, VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME)) bits |= UML_EXT_FENCE;
        if (!strcmp(name, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) bits |= UML_EXT_SEMAPHORE;
        if (!strcmp(name, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME)) bits |= UML_EXT_MEMORY;
        if (!strcmp(name, VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME)) bits |= FORMAT_LIST;
        if (!strcmp(name, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME)) bits |= PROVOKING;
    }
    for (int i = 0; p && i < UML_MAX_CHAIN; ++i, p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NESTED_COMMAND_BUFFER_FEATURES_EXT) {
            const VkPhysicalDeviceNestedCommandBufferFeaturesEXT *nested = (const void *)p;
            if (nested->nestedCommandBuffer) bits |= UML_NESTED;
            if (nested->nestedCommandBufferRendering) bits |= UML_NESTED_RENDER;
            if (nested->nestedCommandBufferSimultaneousUse) bits |= UML_NESTED_SIMULTANEOUS;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT) {
            const VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT *unused = (const void *)p;
            if (unused->dynamicRenderingUnusedAttachments) bits |= UML_UNUSED_FEATURE;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_REPLICATED_COMPOSITES_FEATURES_EXT) {
            const VkPhysicalDeviceShaderReplicatedCompositesFeaturesEXT *r = (const void *)p;
            if (r->shaderReplicatedComposites) bits |= UML_REPLICATED_FEATURE;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT) {
            const VkPhysicalDeviceProvokingVertexFeaturesEXT *pv = (const void *)p;
            if (pv->provokingVertexLast) bits |= LAST_VERTEX;
            if (pv->transformFeedbackPreservesProvokingVertex) bits |= XFB_PRESERVE;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES) {
            const VkPhysicalDeviceVulkan11Features *v = (const void *)p;
            bits |= (!!v->storageBuffer16BitAccess) | ((!!v->uniformAndStorageBuffer16BitAccess) << 1) |
                    ((!!v->storagePushConstant16) << 2) | ((!!v->storageInputOutput16) << 3) |
                    ((!!v->variablePointersStorageBuffer) << 4) | ((!!v->variablePointers) << 5) |
                    ((!!v->samplerYcbcrConversion) << 6) | ((!!v->shaderDrawParameters) << 7) |
                    ((!!v->multiview) << 8) | ((!!v->multiviewGeometryShader) << 9) |
                    ((!!v->multiviewTessellationShader) << 10);
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            ci->pEnabledFeatures = &((const VkPhysicalDeviceFeatures2 *)p)->features;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES) {
            const VkPhysicalDeviceSamplerYcbcrConversionFeatures *y = (const void *)p;
            bits |= (!!y->samplerYcbcrConversion) << 6;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES) {
            const VkPhysicalDeviceShaderDrawParametersFeatures *d = (const void *)p;
            bits |= (!!d->shaderDrawParameters) << 7;
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES) {
            const VkPhysicalDeviceMultiviewFeatures *m = (const void *)p;
            bits |= ((!!m->multiview) << 8) | ((!!m->multiviewGeometryShader) << 9) |
                    ((!!m->multiviewTessellationShader) << 10);
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES) {
            const VkPhysicalDevice16BitStorageFeatures *s = (const void *)p;
            bits |= (!!s->storageBuffer16BitAccess) | ((!!s->uniformAndStorageBuffer16BitAccess) << 1) |
                    ((!!s->storagePushConstant16) << 2) | ((!!s->storageInputOutput16) << 3);
        } else if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES) {
            const VkPhysicalDeviceVariablePointersFeatures *v = (const void *)p;
            bits |= ((!!v->variablePointersStorageBuffer) << 4) | ((!!v->variablePointers) << 5);
        }
    }
    return bits;
}
static VkResult allocate_chain(VkDevice device, const VkMemoryAllocateInfo *info, VkDeviceMemory *out) {
    if (find_next(info->pNext,VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO) ||
        find_next(info->pNext,VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR))
        return external_allocate(device,info,out);
    const VkMemoryDedicatedAllocateInfo *ded = NULL;
    VkMemoryAllocateFlags address = 0;
    uint64_t opaque = 0;
    const VkBaseInStructure *p = info->pNext;
    for (int i = 0; p; ++i, p = p->pNext) {
        if (i >= 3) return VK_ERROR_FEATURE_NOT_PRESENT;
        if (p->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO && !ded) {
            ded = (const void *)p;
            if (ded->buffer && ded->image) return VK_ERROR_FEATURE_NOT_PRESENT;
        } else if (p->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO) {
            // In a singleton group the only valid nonempty mask is device 0.
            const VkMemoryAllocateFlagsInfo *flags = (const void *)p;
            address = flags->flags & ~VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT;
            if (((flags->flags & VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT) && flags->deviceMask != 1) ||
                (address && guest_api() < VK_API_VERSION_1_4) ||
                (address & ~(VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT | VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT)))
                return VK_ERROR_FEATURE_NOT_PRESENT;
        } else if (p->sType == VK_STRUCTURE_TYPE_MEMORY_OPAQUE_CAPTURE_ADDRESS_ALLOCATE_INFO) {
            opaque = ((const VkMemoryOpaqueCaptureAddressAllocateInfo *)p)->opaqueCaptureAddress;
        } else return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    if (opaque && !(address & VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_CAPTURE_REPLAY_BIT)) return VK_ERROR_FEATURE_NOT_PRESENT;
    VkMemoryAllocateInfo plain = *info;
    plain.pNext = NULL;
    bool dedicated = ded && (ded->buffer || ded->image);
    if (!address && !dedicated) return wrap_vkAllocateMemory(device, &plain, NULL, out);
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct query_request q = {.id = object_id((uintptr_t)device, true),
        .object = !dedicated ? 0 : ded->buffer ? (uintptr_t)ded->buffer : (uintptr_t)ded->image,
        .type = !dedicated ? 0 : ded->buffer ? QUERY_BUFFER : QUERY_IMAGE};
    input(&q, sizeof(q));
    input(&plain, sizeof(plain));
    if (address) { input(&address, sizeof(address)); input(&opaque, sizeof(opaque)); }
    call_host(address ? ADDRESS_ALLOC : DEDICATED_ALLOC);
    VkResult result;
    output(&result, sizeof(result));
    if (!result) {
        output_objects(out, 1, T_VkDeviceMemory, false);
        track_allocation(device, *out, info->memoryTypeIndex, address != 0);
    }
    end_call();
    return result;
}
/* Preserve the application's headers, unknown structures and order. */
static void fill_chain(void *chain, const void *value, size_t bytes) {
    // Reading a concrete VkPhysicalDevice* as VkBaseOutStructure violates
    // strict aliasing at -O2. Copy the common header and retain caller links.
    VkStructureType type;
    memcpy(&type, value, sizeof(type));
    for (int i = 0; chain && i < UML_MAX_CHAIN; ++i) {
        VkBaseOutStructure header;
        memcpy(&header, chain, sizeof(header));
        if (header.sType == type) {
            memcpy((uint8_t *)chain + sizeof(header), (const uint8_t *)value + sizeof(header),
                   bytes - sizeof(header));
            return;
        }
        chain = header.pNext;
    }
}
static uint32_t copy_layouts(VkImageLayout *ptr, uint32_t *capacity, const VkImageLayout *src, uint32_t count) {
    if (!ptr) return count;
    if (*capacity < count) count = *capacity;
    if (count) memcpy(ptr, src, count*sizeof(*ptr));
    return count;
}
static void read14(uint64_t id, uint32_t op, void *chain) {
    input(&id, 8);
    call_host(op);
    if (op == FEATURES_14) {
        struct feature14 f;
        output(&f, sizeof(f));
        fill_promoted(chain, &f);
        fill_chain(chain, &f.v12, sizeof(f.v12));
        fill_chain(chain, &f.v13, sizeof(f.v13));
        fill_chain(chain, &f.v14, sizeof(f.v14));
    } else {
        struct property14 p;
        output(&p, sizeof(p));
        fill_promoted_properties(chain, &p);
        fill_chain(chain, &p.v12, sizeof(p.v12));
        fill_chain(chain, &p.v13, sizeof(p.v13));
        VkPhysicalDeviceVulkan14Properties *dst = (void *)find_next(chain, p.v14.sType);
        uint32_t ns = p.v14.copySrcLayoutCount, nd = p.v14.copyDstLayoutCount;
        if (ns > 128 || nd > 128) fail();
        const VkImageLayout *srcs = ns ? pull(ns*sizeof(*srcs)) : NULL;
        const VkImageLayout *dsts = nd ? pull(nd*sizeof(*dsts)) : NULL;
        VkPhysicalDeviceHostImageCopyProperties *copy = (void *)find_next(chain, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES);
        if (copy) {
            copy->copySrcLayoutCount = copy_layouts(copy->pCopySrcLayouts, &copy->copySrcLayoutCount, srcs, ns);
            copy->copyDstLayoutCount = copy_layouts(copy->pCopyDstLayouts, &copy->copyDstLayoutCount, dsts, nd);
            memcpy(copy->optimalTilingLayoutUUID, p.v14.optimalTilingLayoutUUID, VK_UUID_SIZE);
            copy->identicalMemoryTypeRequirements = p.v14.identicalMemoryTypeRequirements;
        }
        if (dst) {
            p.v14.copySrcLayoutCount = copy_layouts(dst->pCopySrcLayouts, &dst->copySrcLayoutCount, srcs, ns);
            p.v14.copyDstLayoutCount = copy_layouts(dst->pCopyDstLayouts, &dst->copyDstLayoutCount, dsts, nd);
            p.v14.pCopySrcLayouts = dst->pCopySrcLayouts;
            p.v14.pCopyDstLayouts = dst->pCopyDstLayouts;
            fill_chain(chain, &p.v14, sizeof(p.v14));
        }
    }
}
static void fill_provoking(struct query_request q, void *chain, VkStructureType type) {
    if (!find_next(chain, type)) return;
    q.type = QUERY_EXTENSIONS;
    q.object = 1;
    input(&q, sizeof(q));
    call_host(QUERY_11);
    struct provoking_info pv;
    output(&pv, sizeof(pv));
    fill_chain(chain, &pv.features, sizeof(pv.features));
    fill_chain(chain, &pv.props, sizeof(pv.props));
}
static void fill_nested(struct query_request q, void *chain, VkStructureType type) {
    if (!interop_api || (!find_next(chain,type) && !find_next(chain,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT))) return;
    q.type = QUERY_NESTED;
    input(&q,sizeof(q));
    call_host(QUERY_11);
    struct nested_info nested;
    output(&nested,sizeof(nested));
    fill_chain(chain,&nested.features,sizeof(nested.features));
    fill_chain(chain,&nested.props,sizeof(nested.props));
    fill_chain(chain,&nested.unused,sizeof(nested.unused));
}
static void wrap_vkGetPhysicalDeviceProperties2(VkPhysicalDevice gpu, VkPhysicalDeviceProperties2 *props) {
    BEGIN_CALL();
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_PROPERTIES};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    output(&props->properties, sizeof(props->properties));
    VkPhysicalDeviceIDProperties id;
    VkPhysicalDeviceSubgroupProperties group;
    output(&id,sizeof(id));
    output(&group,sizeof(group));
    /* The profile currently masks the Vulkan 1.4 rotate features. The
     * corresponding subgroup operations must agree in both query forms. */
    group.supportedOperations &= ~(VK_SUBGROUP_FEATURE_ROTATE_BIT | VK_SUBGROUP_FEATURE_ROTATE_CLUSTERED_BIT);
    fill_chain(props->pNext,&id,sizeof(id));
    fill_chain(props->pNext,&group,sizeof(group));
    VkPhysicalDeviceVulkan11Properties all = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES};
    bool aggregate = find_next(props->pNext,all.sType) != NULL;
    if (props->pNext) {
        q.type = QUERY_PROPERTIES_11;
        input(&q, sizeof(q));
        call_host(QUERY_11);
        struct properties_11 extra;
        output(&extra, sizeof(extra));
        fill_chain(props->pNext, &extra.views, sizeof(extra.views));
        fill_chain(props->pNext, &extra.clipping, sizeof(extra.clipping));
        VkPhysicalDeviceProtectedMemoryProperties pm = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_PROPERTIES};
        fill_chain(props->pNext,&pm,sizeof(pm));
        if (aggregate) {
            memcpy(all.deviceUUID,id.deviceUUID,sizeof(all.deviceUUID));
            memcpy(all.driverUUID,id.driverUUID,sizeof(all.driverUUID));
            memcpy(all.deviceLUID,id.deviceLUID,sizeof(all.deviceLUID));
            all.deviceNodeMask = id.deviceNodeMask;
            all.deviceLUIDValid = id.deviceLUIDValid;
            all.subgroupSize = group.subgroupSize;
            all.subgroupSupportedStages = group.supportedStages;
            all.subgroupSupportedOperations = group.supportedOperations;
            all.subgroupQuadOperationsInAllStages = group.quadOperationsInAllStages;
            all.pointClippingBehavior = extra.clipping.pointClippingBehavior;
            all.maxMultiviewViewCount = extra.views.maxMultiviewViewCount;
            all.maxMultiviewInstanceIndex = extra.views.maxMultiviewInstanceIndex;
        }
    }
    fill_provoking(q, props->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_PROPERTIES_EXT);
    if (desktop_api && (find_next(props->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT) ||
        find_next(props->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_PROPERTIES_EXT) ||
        find_next(props->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES_EXT))) {
        struct desktop_caps caps = desktop_caps(q.id);
        fill_chain(props->pNext,&caps.limits,sizeof(caps.limits));
        fill_chain(props->pNext,&caps.colors,sizeof(caps.colors));
        fill_chain(props->pNext,&caps.divisor,sizeof(caps.divisor));
    }
    fill_nested(q, props->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NESTED_COMMAND_BUFFER_PROPERTIES_EXT);
    if (guest_api() >= VK_API_VERSION_1_2 && props->pNext) read14(q.id, PROPERTIES_14, props->pNext);
    if (aggregate || find_next(props->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES)) {
        VkPhysicalDeviceMaintenance3Properties m;
        q.type = QUERY_MAINTENANCE_3;
        input(&q, sizeof(q));
        call_host(QUERY_11);
        output(&m,sizeof(m));
        fill_chain(props->pNext,&m,sizeof(m));
        all.maxPerSetDescriptors = m.maxPerSetDescriptors;
        all.maxMemoryAllocationSize = m.maxMemoryAllocationSize;
        fill_chain(props->pNext,&all,sizeof(all));
    }
    end_call();
}
static void requirements(VkDevice d, uintptr_t object, uint32_t type, VkMemoryRequirements2 *req) {
    BEGIN_CALL();
    if (type==QUERY_IMAGE && shared_requirements(object,&req->memoryRequirements,req->pNext)) { end_call(); return; }
    struct query_request q = {.id = object_id((uintptr_t)d, true), .object = object, .type = type};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    output(&req->memoryRequirements, sizeof(req->memoryRequirements));
    fill_chain(req->pNext, pull(sizeof(VkMemoryDedicatedRequirements)), sizeof(VkMemoryDedicatedRequirements));
    end_call();
}
static void wrap_vkGetBufferMemoryRequirements2(VkDevice d, const VkBufferMemoryRequirementsInfo2 *info,
                                                VkMemoryRequirements2 *req) {
    requirements(d, (uintptr_t)info->buffer, QUERY_BUFFER, req);
}
static void wrap_vkGetImageMemoryRequirements2(VkDevice d, const VkImageMemoryRequirementsInfo2 *info,
                                               VkMemoryRequirements2 *req) {
    requirements(d, (uintptr_t)info->image, QUERY_IMAGE, req);
}
static void wrap_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice gpu, VkPhysicalDeviceFeatures2 *features) {
    if (!features->pNext) { wrap_vkGetPhysicalDeviceFeatures(gpu, &features->features); return; }
    BEGIN_CALL();
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_FEATURES_11};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    output(&features->features, sizeof(features->features));
    struct shader_features chain;
    output(&chain, sizeof(chain));
    struct features_11 extra;
    output(&extra, sizeof(extra));
    VkPhysicalDeviceShaderReplicatedCompositesFeaturesEXT repl = {
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_REPLICATED_COMPOSITES_FEATURES_EXT};
    if (find_next(features->pNext,repl.sType)) {
        if (shader_api) {
            q.type = QUERY_EXTENSIONS;
            input(&q,sizeof(q));
            call_host(QUERY_11);
            uint32_t bits;
            output(&bits,sizeof(bits));
            repl.shaderReplicatedComposites = !!(bits & UML_REPLICATED_EXT);
        }
        fill_chain(features->pNext,&repl,sizeof(repl));
    }
    fill_provoking(q, features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT);
    if (desktop_api && (find_next(features->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT) ||
        find_next(features->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT) ||
        find_next(features->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT) ||
        find_next(features->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT))) {
        struct desktop_caps caps = desktop_caps(q.id);
        fill_chain(features->pNext,&caps.xfb,sizeof(caps.xfb));
        fill_chain(features->pNext,&caps.conditional,sizeof(caps.conditional));
        fill_chain(features->pNext,&caps.clip,sizeof(caps.clip));
        fill_chain(features->pNext,&caps.border,sizeof(caps.border));
    }
    fill_nested(q, features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_NESTED_COMMAND_BUFFER_FEATURES_EXT);
    VkPhysicalDeviceProtectedMemoryFeatures protected = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES};
    fill_chain(features->pNext, &protected, sizeof(protected));
    fill_chain(features->pNext, &extra.ycbcr, sizeof(extra.ycbcr));
    fill_chain(features->pNext, &extra.draw, sizeof(extra.draw));
    fill_chain(features->pNext, &extra.views, sizeof(extra.views));
    fill_chain(features->pNext, &chain.storage, sizeof(chain.storage));
    fill_chain(features->pNext, &chain.pointers, sizeof(chain.pointers));
    VkPhysicalDeviceVulkan11Features all = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
        .storageBuffer16BitAccess=chain.storage.storageBuffer16BitAccess,
        .uniformAndStorageBuffer16BitAccess=chain.storage.uniformAndStorageBuffer16BitAccess,
        .storagePushConstant16=chain.storage.storagePushConstant16, .storageInputOutput16=chain.storage.storageInputOutput16,
        .multiview=extra.views.multiview, .multiviewGeometryShader=extra.views.multiviewGeometryShader,
        .multiviewTessellationShader=extra.views.multiviewTessellationShader,
        .variablePointersStorageBuffer=chain.pointers.variablePointersStorageBuffer,
        .variablePointers=chain.pointers.variablePointers, .samplerYcbcrConversion=extra.ycbcr.samplerYcbcrConversion,
        .shaderDrawParameters=extra.draw.shaderDrawParameters};
    fill_chain(features->pNext,&all,sizeof(all));
    if (guest_api() >= VK_API_VERSION_1_2) read14(q.id, FEATURES_14, features->pNext);
    end_call();
}
static void wrap_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties2 *props) {
    wrap_vkGetPhysicalDeviceMemoryProperties(gpu, &props->memoryProperties);
}
static void wrap_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice gpu, VkFormat format, VkFormatProperties2 *props) {
    if (guest_api() < VK_API_VERSION_1_4 || !find_next(props->pNext, VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3)) {
        wrap_vkGetPhysicalDeviceFormatProperties(gpu, format, &props->formatProperties);
        return;
    }
    BEGIN_CALL();
    send_object((uintptr_t)gpu, true);
    input(&format, sizeof(format));
    call_host(COPY_FORMAT);
    output(&props->formatProperties, sizeof(props->formatProperties));
    fill_chain(props->pNext, pull(sizeof(VkFormatProperties3)), sizeof(VkFormatProperties3));
    end_call();
}
static VkResult wrap_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice gpu,
        const VkPhysicalDeviceImageFormatInfo2 *info, VkImageFormatProperties2 *props) {
    /* The core queries both require an all-zero result on unsupported
     * formats. The host omits the payload on that error. */
    props->imageFormatProperties = (VkImageFormatProperties){0};
    const VkBaseInStructure *p = info->pNext;
    if (p && p->sType==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO) {
        const VkPhysicalDeviceExternalImageFormatInfo *ext=(const void *)p;
        if (ext->handleType) return shared_image_caps(gpu,info,ext,props);
        p=p->pNext;
    }
    if (p && (p->pNext || p->sType != VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    send_object((uintptr_t)gpu, true);
    VkPhysicalDeviceImageFormatInfo2 plain = *info;
    plain.pNext = NULL;
    input(&plain, sizeof(plain));
    send_formats(p);
    call_host(IMAGE_FORMAT_2);
    VkResult result;
    output(&result, sizeof(result));
    if (!result) {
        output(&props->imageFormatProperties, sizeof(props->imageFormatProperties));
        VkSamplerYcbcrConversionImageFormatProperties y;
        output(&y, sizeof(y));
        fill_chain(props->pNext, &y, sizeof(y));
    }
    end_call();
    return result;
}
static void wrap_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice gpu, uint32_t *n,
                                                           VkQueueFamilyProperties2 *props) {
    VkQueueFamilyProperties families[32];
    if (props && *n > 32) *n = 32;
    wrap_vkGetPhysicalDeviceQueueFamilyProperties(gpu, n, props ? families : NULL);
    if (props) for (uint32_t i = 0; i < *n; ++i) props[i].queueFamilyProperties = families[i];
}
static void wrap_vkGetPhysicalDeviceSparseImageFormatProperties2(VkPhysicalDevice gpu,
        const VkPhysicalDeviceSparseImageFormatInfo2 *info, uint32_t *n, VkSparseImageFormatProperties2 *props) {
    VkSparseImageFormatProperties list[32];
    if (props && *n > 32) *n = 32;
    wrap_vkGetPhysicalDeviceSparseImageFormatProperties(gpu, info->format, info->type, info->samples,
        info->usage, info->tiling, n, props ? list : NULL);
    if (props) for (uint32_t i = 0; i < *n; ++i) props[i].properties = list[i];
}
static void wrap_vkGetImageSparseMemoryRequirements2(VkDevice d, const VkImageSparseMemoryRequirementsInfo2 *info,
                                                      uint32_t *n, VkSparseImageMemoryRequirements2 *props) {
    VkSparseImageMemoryRequirements list[32];
    if (props && *n > 32) *n = 32;
    wrap_vkGetImageSparseMemoryRequirements(d, info->image, n, props ? list : NULL);
    if (props) for (uint32_t i = 0; i < *n; ++i) props[i].memoryRequirements = list[i];
}
static void wrap_vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice gpu,
        const VkPhysicalDeviceExternalBufferInfo *info, VkExternalBufferProperties *props) {
    external_properties(gpu,info,props);
}
static void wrap_vkGetPhysicalDeviceExternalSemaphoreProperties(VkPhysicalDevice gpu,
        const VkPhysicalDeviceExternalSemaphoreInfo *info, VkExternalSemaphoreProperties *props) {
    props->exportFromImportedHandleTypes = props->compatibleHandleTypes = props->externalSemaphoreFeatures = 0;
    const VkSemaphoreTypeCreateInfo *type=find_next(info->pNext,VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
    if (!type || type->semaphoreType==VK_SEMAPHORE_TYPE_BINARY) {
        binary_properties(gpu,info->handleType,props);
        return;
    }
    if (!timeline_api || type->semaphoreType!=VK_SEMAPHORE_TYPE_TIMELINE || info->handleType!=SEM_OPAQUE) return;
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    VkPhysicalDeviceFeatures2 caps={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&timeline};
    wrap_vkGetPhysicalDeviceFeatures2(gpu,&caps);
    if (timeline.timelineSemaphore) {
        props->compatibleHandleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
        props->externalSemaphoreFeatures = VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT;
    }
}
static void wrap_vkGetPhysicalDeviceExternalFenceProperties(VkPhysicalDevice gpu,
        const VkPhysicalDeviceExternalFenceInfo *info, VkExternalFenceProperties *props) {
    props->exportFromImportedHandleTypes = props->compatibleHandleTypes = props->externalFenceFeatures = 0;
    fence_properties(gpu,info->handleType,props);
}
static PFN_vkVoidFunction lookup_11(const char *name) {
    if (guest_api() >= VK_API_VERSION_1_4) {
        ENTRY(vkGetFenceFdKHR);
        ENTRY(vkImportFenceFdKHR);
        ENTRY(vkGetSemaphoreFdKHR);
        ENTRY(vkImportSemaphoreFdKHR);
        ENTRY(vkGetMemoryFdKHR);
        ENTRY(vkGetMemoryFdPropertiesKHR);
    }
    ENTRY(vkEnumerateInstanceVersion);
    ENTRY(vkGetDeviceQueue2);
#define PROMOTED(fn) ENTRY(fn); if (!strcmp(name, #fn "KHR")) return (PFN_vkVoidFunction)wrap_##fn
    PROMOTED(vkEnumeratePhysicalDeviceGroups);
    PROMOTED(vkGetPhysicalDeviceProperties2);
    PROMOTED(vkGetPhysicalDeviceFeatures2);
    PROMOTED(vkGetPhysicalDeviceMemoryProperties2);
    PROMOTED(vkGetPhysicalDeviceFormatProperties2);
    PROMOTED(vkGetPhysicalDeviceImageFormatProperties2);
    PROMOTED(vkGetPhysicalDeviceQueueFamilyProperties2);
    PROMOTED(vkGetPhysicalDeviceSparseImageFormatProperties2);
    PROMOTED(vkGetPhysicalDeviceExternalBufferProperties);
    PROMOTED(vkGetPhysicalDeviceExternalSemaphoreProperties);
    PROMOTED(vkGetPhysicalDeviceExternalFenceProperties);
    PROMOTED(vkGetBufferMemoryRequirements2);
    PROMOTED(vkGetImageMemoryRequirements2);
    PROMOTED(vkGetImageSparseMemoryRequirements2);
    PROMOTED(vkBindBufferMemory2);
    PROMOTED(vkBindImageMemory2);
    PROMOTED(vkTrimCommandPool);
    PROMOTED(vkGetDescriptorSetLayoutSupport);
#undef PROMOTED
    return NULL;
}

static bool addresses_supported(VkPhysicalDevice gpu, const struct feature14 *requested) {
    VkPhysicalDeviceVulkan12Features v = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 caps = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&v};
    wrap_vkGetPhysicalDeviceFeatures2(gpu, &caps);
    return requested->v12.bufferDeviceAddress && v.bufferDeviceAddress &&
        (!requested->v12.bufferDeviceAddressCaptureReplay || v.bufferDeviceAddressCaptureReplay);
}
