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
        if (!strcmp(name, VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME)) bits |= FORMAT_LIST;
        if (!strcmp(name, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME)) bits |= PROVOKING;
    }
    for (int i = 0; p && i < 32; ++i, p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT) {
            const VkPhysicalDeviceProvokingVertexFeaturesEXT *pv = (const void *)p;
            if (pv->provokingVertexLast) bits |= LAST_VERTEX;
            if (pv->transformFeedbackPreservesProvokingVertex) bits |= XFB_PRESERVE;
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
    const VkMemoryDedicatedAllocateInfo *ded = NULL;
    const VkBaseInStructure *p = info->pNext;
    for (int i = 0; p; ++i, p = p->pNext) {
        if (i >= 2) return VK_ERROR_FEATURE_NOT_PRESENT;
        if (p->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO && !ded) {
            ded = (const void *)p;
            if (ded->buffer && ded->image) return VK_ERROR_FEATURE_NOT_PRESENT;
        } else if (p->sType == VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO) {
            // In a singleton group the only valid nonempty mask is device 0.
            const VkMemoryAllocateFlagsInfo *flags = (const void *)p;
            if (flags->flags && (flags->flags != VK_MEMORY_ALLOCATE_DEVICE_MASK_BIT || flags->deviceMask != 1))
                return VK_ERROR_FEATURE_NOT_PRESENT;
        } else return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    VkMemoryAllocateInfo plain = *info;
    plain.pNext = NULL;
    if (!ded || (!ded->buffer && !ded->image)) return wrap_vkAllocateMemory(device, &plain, NULL, out);
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct query_request q = {.id = object_id((uintptr_t)device, true),
        .object = ded->buffer ? (uintptr_t)ded->buffer : (uintptr_t)ded->image,
        .type = ded->buffer ? QUERY_BUFFER : QUERY_IMAGE};
    input(&q, sizeof(q));
    input(&plain, sizeof(plain));
    call_host(DEDICATED_ALLOC);
    VkResult result;
    output(&result, sizeof(result));
    if (!result) output_objects(out, 1, T_VkDeviceMemory, false);
    end_call();
    return result;
}
/* Preserve the application's headers, unknown structures and order. */
static void fill_chain(void *chain, const void *value, size_t bytes) {
    // Reading a concrete VkPhysicalDevice* as VkBaseOutStructure violates
    // strict aliasing at -O2. Copy the common header and retain caller links.
    VkStructureType type;
    memcpy(&type, value, sizeof(type));
    for (int i = 0; chain && i < 32; ++i) {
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
static void read14(uint64_t id, uint32_t op, void *chain) {
    input(&id, 8);
    call_host(op);
    if (op == FEATURES_14) {
        struct feature14 f;
        output(&f, sizeof(f));
        VkPhysicalDeviceDescriptorIndexingFeatures indexing = {
            .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
        COPY_INDEX(indexing, f.v12, shaderInputAttachmentArrayDynamicIndexing, runtimeDescriptorArray);
        fill_chain(chain, &indexing, sizeof(indexing));
        fill_chain(chain, &f.v12, sizeof(f.v12));
        fill_chain(chain, &f.v13, sizeof(f.v13));
        fill_chain(chain, &f.v14, sizeof(f.v14));
        VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
            .timelineSemaphore=f.v12.timelineSemaphore};
        VkPhysicalDeviceSynchronization2Features sync = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES,
            .synchronization2=f.v13.synchronization2};
        VkPhysicalDeviceDynamicRenderingFeatures render = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
            .dynamicRendering=f.v13.dynamicRendering};
        VkPhysicalDeviceMaintenance6Features maintenance = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES,
            .maintenance6=f.v14.maintenance6};
        fill_chain(chain, &timeline, sizeof(timeline));
        fill_chain(chain, &sync, sizeof(sync));
        fill_chain(chain, &render, sizeof(render));
        fill_chain(chain, &maintenance, sizeof(maintenance));
    } else {
        struct property14 p;
        output(&p, sizeof(p));
        VkPhysicalDeviceDescriptorIndexingProperties indexing = {
            .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
        COPY_INDEX(indexing, p.v12, maxUpdateAfterBindDescriptorsInAllPools, maxDescriptorSetUpdateAfterBindInputAttachments);
        fill_chain(chain, &indexing, sizeof(indexing));
        fill_chain(chain, &p.v12, sizeof(p.v12));
        fill_chain(chain, &p.v13, sizeof(p.v13));
        VkPhysicalDeviceVulkan14Properties *dst = (void *)find_next(chain, p.v14.sType);
        if (dst) {
            // Host image copy is unavailable. Preserve application-owned arrays.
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
static void wrap_vkGetPhysicalDeviceProperties2(VkPhysicalDevice gpu, VkPhysicalDeviceProperties2 *props) {
    BEGIN_CALL();
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_PROPERTIES};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    output(&props->properties, sizeof(props->properties));
    fill_chain(props->pNext, pull(sizeof(VkPhysicalDeviceIDProperties)), sizeof(VkPhysicalDeviceIDProperties));
    fill_chain(props->pNext, pull(sizeof(VkPhysicalDeviceSubgroupProperties)), sizeof(VkPhysicalDeviceSubgroupProperties));
    if (props->pNext) {
        q.type = QUERY_PROPERTIES_11;
        input(&q, sizeof(q));
        call_host(QUERY_11);
        struct properties_11 extra;
        output(&extra, sizeof(extra));
        fill_chain(props->pNext, &extra.views, sizeof(extra.views));
        fill_chain(props->pNext, &extra.clipping, sizeof(extra.clipping));
    }
    fill_provoking(q, props->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_PROPERTIES_EXT);
    if (guest_api() >= VK_API_VERSION_1_2 && props->pNext) read14(q.id, PROPERTIES_14, props->pNext);
    VkBaseOutStructure *p = props->pNext;
    for (int i = 0; p && i < 32; ++i, p = p->pNext) {
        if (p->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES) continue;
        q.type = QUERY_MAINTENANCE_3;
        input(&q, sizeof(q));
        call_host(QUERY_11);
        fill_chain(p, pull(sizeof(VkPhysicalDeviceMaintenance3Properties)), sizeof(VkPhysicalDeviceMaintenance3Properties));
        break;
    }
    end_call();
}
static void requirements(VkDevice d, uintptr_t object, uint32_t type, VkMemoryRequirements2 *req) {
    BEGIN_CALL();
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
    fill_provoking(q, features->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT);
    VkPhysicalDeviceProtectedMemoryFeatures protected = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES};
    fill_chain(features->pNext, &protected, sizeof(protected));
    fill_chain(features->pNext, &extra.ycbcr, sizeof(extra.ycbcr));
    fill_chain(features->pNext, &extra.draw, sizeof(extra.draw));
    fill_chain(features->pNext, &extra.views, sizeof(extra.views));
    fill_chain(features->pNext, &chain.storage, sizeof(chain.storage));
    fill_chain(features->pNext, &chain.pointers, sizeof(chain.pointers));
    if (guest_api() >= VK_API_VERSION_1_2) read14(q.id, FEATURES_14, features->pNext);
    end_call();
}
static void wrap_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties2 *props) {
    wrap_vkGetPhysicalDeviceMemoryProperties(gpu, &props->memoryProperties);
}
static void wrap_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice gpu, VkFormat format, VkFormatProperties2 *props) {
    wrap_vkGetPhysicalDeviceFormatProperties(gpu, format, &props->formatProperties);
}
static VkResult wrap_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice gpu,
        const VkPhysicalDeviceImageFormatInfo2 *info, VkImageFormatProperties2 *props) {
    const VkBaseInStructure *p = info->pNext;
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
    props->externalMemoryProperties = (VkExternalMemoryProperties){0};
}
static void wrap_vkGetPhysicalDeviceExternalSemaphoreProperties(VkPhysicalDevice gpu,
        const VkPhysicalDeviceExternalSemaphoreInfo *info, VkExternalSemaphoreProperties *props) {
    props->exportFromImportedHandleTypes = props->compatibleHandleTypes = props->externalSemaphoreFeatures = 0;
}
static void wrap_vkGetPhysicalDeviceExternalFenceProperties(VkPhysicalDevice gpu,
        const VkPhysicalDeviceExternalFenceInfo *info, VkExternalFenceProperties *props) {
    props->exportFromImportedHandleTypes = props->compatibleHandleTypes = props->externalFenceFeatures = 0;
}
static PFN_vkVoidFunction lookup_11(const char *name) {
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
