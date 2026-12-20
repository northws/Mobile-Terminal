/* Descriptor update templates contain guest byte offsets into opaque data.
 * Keep the template in the guest and marshal its expanded typed writes. */
struct uml_template {
    uint32_t count;
    VkPipelineBindPoint bind;
    VkDescriptorUpdateTemplateEntry entries[];
};
static size_t descriptor_bytes(VkDescriptorType t) {
    switch (t) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return sizeof(VkDescriptorImageInfo);
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return sizeof(VkBufferView);
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: return sizeof(VkDescriptorBufferInfo);
    default: return 0;
    }
}
static VkResult wrap_vkCreateDescriptorUpdateTemplate(VkDevice device,
        const VkDescriptorUpdateTemplateCreateInfo *ci, const VkAllocationCallbacks *a,
        VkDescriptorUpdateTemplate *out) {
    bool push = ci->templateType == VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS;
    if ((push ? guest_api() < VK_API_VERSION_1_4 : ci->templateType != VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET) || ci->flags)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    uint32_t n = ci->descriptorUpdateEntryCount;
    if (n > MAX_OBJECTS) return VK_ERROR_OUT_OF_HOST_MEMORY;
    for (uint32_t i = 0; i < n; ++i) {
        const VkDescriptorUpdateTemplateEntry *e = ci->pDescriptorUpdateEntries+i;
        if (e->descriptorType == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK) {
            if (!interop_api || push || !e->descriptorCount || e->descriptorCount > MAX_PACKET ||
                ((e->dstArrayElement | e->descriptorCount) & 3) || e->offset > SIZE_MAX-e->descriptorCount)
                return VK_ERROR_FEATURE_NOT_PRESENT;
            continue;
        }
        size_t unit = descriptor_bytes(e->descriptorType);
        if (!unit || !e->descriptorCount || e->descriptorCount > MAX_OBJECTS || e->offset > SIZE_MAX-unit ||
            (e->stride && e->descriptorCount-1 > (SIZE_MAX-e->offset-unit)/e->stride))
            return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    struct uml_template *t = malloc(sizeof(*t) + n * sizeof(*t->entries));
    if (!t) return VK_ERROR_OUT_OF_HOST_MEMORY;
    t->count = n;
    t->bind = push ? ci->pipelineBindPoint : VK_PIPELINE_BIND_POINT_GRAPHICS;
    if (n) memcpy(t->entries, ci->pDescriptorUpdateEntries, n*sizeof(*t->entries));
    *out = (VkDescriptorUpdateTemplate)t;
    return VK_SUCCESS;
}
static void wrap_vkDestroyDescriptorUpdateTemplate(VkDevice d, VkDescriptorUpdateTemplate t,
                                                    const VkAllocationCallbacks *a) { release_local((void *)t); }
static void expand_template(VkDevice d, VkDescriptorSet set, VkCommandBuffer cmd,
        VkPipelineLayout layout, uint32_t index, bool second,
        VkDescriptorUpdateTemplate handle, const void *data) {
    const struct uml_template *t = (const void *)handle;
    for (uint32_t first = 0; first < t->count;) {
        VkWriteDescriptorSet writes[64];
        VkWriteDescriptorSetInlineUniformBlock blocks[64];
        void *scratch[64] = {0};
        uint32_t count = 0;
        size_t used = 0;
        while (first < t->count && count < 64) {
            const VkDescriptorUpdateTemplateEntry *entry = t->entries + first;
            bool inlined = entry->descriptorType == VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK;
            size_t unit = inlined ? 1 : descriptor_bytes(entry->descriptorType);
            size_t bytes = unit * entry->descriptorCount;
            if (count && used + bytes + 256 > MAX_PACKET / 2) break;
            used += bytes + 256;
            VkWriteDescriptorSet *write = writes + count;
            *write = (VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet=set, .dstBinding=entry->dstBinding, .dstArrayElement=entry->dstArrayElement,
                .descriptorCount=entry->descriptorCount, .descriptorType=entry->descriptorType};
            const uint8_t *src = (const uint8_t *)data + entry->offset;
            if (inlined) {
                blocks[count] = (VkWriteDescriptorSetInlineUniformBlock){
                    .sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK,
                    .dataSize=entry->descriptorCount, .pData=src};
                write->pNext = blocks + count;
            } else {
                const void *values = src;
                if ((entry->descriptorCount != 1 && entry->stride != unit) || ((uintptr_t)src & 7)) {
                    uint8_t *packed = malloc(bytes);
                    if (!packed) {
                        for (uint32_t slot = 0; slot < count; slot++) free(scratch[slot]);
                        pthread_mutex_lock(&lock);
                        lost = true;
                        pthread_mutex_unlock(&lock);
                        return;
                    }
                    for (uint32_t item = 0; item < entry->descriptorCount; item++)
                        memcpy(packed + item*unit, src + item*entry->stride, unit);
                    values = scratch[count] = packed;
                }
                if (entry->descriptorType <= 3 || entry->descriptorType == 10) write->pImageInfo = values;
                else if (entry->descriptorType <= 5) write->pTexelBufferView = values;
                else write->pBufferInfo = values;
            }
            count++;
            first++;
        }
        if (!cmd) wrap_vkUpdateDescriptorSets(d, count, writes, 0, NULL);
        else if (!second) wrap_vkCmdPushDescriptorSet(cmd, t->bind, layout, index, count, writes);
        else {
            VkPushDescriptorSetInfo info = {.sType=VK_STRUCTURE_TYPE_PUSH_DESCRIPTOR_SET_INFO,
                .stageFlags=t->bind == VK_PIPELINE_BIND_POINT_COMPUTE ? VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_ALL_GRAPHICS,
                .layout=layout, .set=index, .descriptorWriteCount=count, .pDescriptorWrites=writes};
            wrap_vkCmdPushDescriptorSet2(cmd, &info);
        }
        for (uint32_t slot = 0; slot < count; slot++) if (scratch[slot]) free(scratch[slot]);
    }
}
static void wrap_vkUpdateDescriptorSetWithTemplate(VkDevice d, VkDescriptorSet set,
        VkDescriptorUpdateTemplate handle, const void *data) {
    expand_template(d, set, NULL, NULL, 0, false, handle, data);
}
static void wrap_vkCmdPushDescriptorSetWithTemplate(VkCommandBuffer cmd, VkDescriptorUpdateTemplate handle,
        VkPipelineLayout layout, uint32_t set, const void *data) {
    expand_template(NULL, NULL, cmd, layout, set, false, handle, data);
}
static void wrap_vkCmdPushDescriptorSetWithTemplate2(VkCommandBuffer cmd, const VkPushDescriptorSetWithTemplateInfo *info) {
    expand_template(NULL, NULL, cmd, info->layout, info->set, true, info->descriptorUpdateTemplate, info->pData);
}
/* A physical device group contains precisely one virtual device. */
static VkResult wrap_vkAcquireNextImage2KHR(VkDevice d, const VkAcquireNextImageInfoKHR *info, uint32_t *i) {
    if (info->deviceMask != 1) return VK_ERROR_FEATURE_NOT_PRESENT;
    return wrap_vkAcquireNextImageKHR(d, info->swapchain, info->timeout, info->semaphore, info->fence, i);
}
static VkResult wrap_vkGetDeviceGroupPresentCapabilitiesKHR(VkDevice d, VkDeviceGroupPresentCapabilitiesKHR *p) {
    memset(p->presentMask, 0, sizeof(p->presentMask));
    p->presentMask[0] = 1;
    p->modes = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
    return VK_SUCCESS;
}
static VkResult wrap_vkGetDeviceGroupSurfacePresentModesKHR(VkDevice d, VkSurfaceKHR surface,
        VkDeviceGroupPresentModeFlagsKHR *modes) {
    *modes = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
    return VK_SUCCESS;
}
static VkResult wrap_vkGetPhysicalDevicePresentRectanglesKHR(VkPhysicalDevice gpu, VkSurfaceKHR s,
        uint32_t *n, VkRect2D *rects) {
    const VkRect2D r = {.extent = {UINT32_MAX, UINT32_MAX}};
    return enumerate(n, rects, &r, 1, sizeof(r));
}
static PFN_vkVoidFunction lookup_device11(const char *name) {
#define CORE11(fn) ENTRY(fn); if (!strcmp(name, #fn "KHR")) return (PFN_vkVoidFunction)wrap_##fn
    CORE11(vkCreateDescriptorUpdateTemplate);
    CORE11(vkDestroyDescriptorUpdateTemplate);
    CORE11(vkUpdateDescriptorSetWithTemplate);
    CORE11(vkGetDeviceGroupPeerMemoryFeatures);
    CORE11(vkCmdSetDeviceMask);
    CORE11(vkCmdDispatchBase);
    CORE11(vkCreateSamplerYcbcrConversion);
    CORE11(vkDestroySamplerYcbcrConversion);
#undef CORE11
    ENTRY(vkAcquireNextImage2KHR);
    ENTRY(vkGetDeviceGroupPresentCapabilitiesKHR);
    ENTRY(vkGetDeviceGroupSurfacePresentModesKHR);
    ENTRY(vkGetPhysicalDevicePresentRectanglesKHR);
    return NULL;
}
