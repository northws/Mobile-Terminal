/* Instance-level 1.1 dispatch. Device-level support stays at 1.0 plus
 * enumerated KHR extensions. No host fds are exposed to Linux clients. */
static VkResult wrap_vkEnumerateInstanceVersion(uint32_t *version) {
    *version = VK_API_VERSION_1_1;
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
    for (int i = 0; p && i < 32; ++i, p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            ci->pEnabledFeatures = &((const VkPhysicalDeviceFeatures2 *)p)->features;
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
    const VkMemoryDedicatedAllocateInfo *ded = info->pNext;
    if (ded->sType != VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO || ded->pNext ||
        (!!ded->buffer == !!ded->image)) return VK_ERROR_FEATURE_NOT_PRESENT;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct query_request q = {.id = object_id((uintptr_t)device, true),
        .object = ded->buffer ? (uintptr_t)ded->buffer : (uintptr_t)ded->image,
        .type = ded->buffer ? QUERY_BUFFER : QUERY_IMAGE};
    VkMemoryAllocateInfo plain = *info;
    plain.pNext = NULL;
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
    const VkBaseOutStructure *header = value;
    VkBaseOutStructure *p = chain;
    for (int i = 0; p && i < 32; ++i, p = p->pNext) {
        if (p->sType == header->sType) {
            memcpy(p + 1, header + 1, bytes - sizeof(*p));
            return;
        }
    }
}
static void wrap_vkGetPhysicalDeviceProperties2(VkPhysicalDevice gpu, VkPhysicalDeviceProperties2 *props) {
    BEGIN_CALL();
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_PROPERTIES};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    output(&props->properties, sizeof(props->properties));
    fill_chain(props->pNext, pull(sizeof(VkPhysicalDeviceIDProperties)), sizeof(VkPhysicalDeviceIDProperties));
    fill_chain(props->pNext, pull(sizeof(VkPhysicalDeviceSubgroupProperties)), sizeof(VkPhysicalDeviceSubgroupProperties));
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
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_FEATURES};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    output(&features->features, sizeof(features->features));
    struct shader_features chain;
    output(&chain, sizeof(chain));
    fill_chain(features->pNext, &chain.storage, sizeof(chain.storage));
    fill_chain(features->pNext, &chain.pointers, sizeof(chain.pointers));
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
    if (info->pNext) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return wrap_vkGetPhysicalDeviceImageFormatProperties(gpu, info->format, info->type, info->tiling,
                                                         info->usage, info->flags, &props->imageFormatProperties);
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
