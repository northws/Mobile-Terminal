/* The fd extension is optional, even on hosts with semaphore support. A
 * QUERY_EXTENSIONS probe also keeps a current guest usable on older hosts. */
static void fence_properties(VkPhysicalDevice gpu,VkExternalFenceHandleTypeFlagBits type,
                             VkExternalFenceProperties *p) {
    if (!interop_api || (type!=FENCE_OPAQUE && type!=FENCE_SYNC)) return;
    BEGIN_CALL();
    struct sync_caps caps={0};
    if (extension_bits(gpu)&UML_EXT_FENCE) {
        send_object((uintptr_t)gpu,true);
        call_host(FENCE_CAPS);
        output(&caps,sizeof(caps));
    }
    end_call();
    if (!(caps.handles&type)) return;
    p->externalFenceFeatures=VK_EXTERNAL_FENCE_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT;
    p->compatibleHandleTypes=caps.joint ? caps.handles : type;
    p->exportFromImportedHandleTypes=caps.reexport[type==FENCE_SYNC];
}
static bool can_share_fence(VkDevice d) {
    return interop_api && (external_devices[(VK_LOADER_DATA *)d-handles]&UML_EXT_FENCE);
}
static VkResult wrap_vkGetFenceFdKHR(VkDevice d,const VkFenceGetFdInfoKHR *info,int *fd) {
    if (!can_share_fence(d) || !info || info->pNext || !fd ||
        (info->handleType!=FENCE_SYNC && info->handleType!=FENCE_OPAQUE)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    return export_ticket(d,(uintptr_t)info->fence,info->handleType==FENCE_SYNC ? FENCE_EXPORT_SYNC : FENCE_EXPORT,fd);
}
static VkResult wrap_vkImportFenceFdKHR(VkDevice d,const VkImportFenceFdInfoKHR *info) {
    if (!can_share_fence(d) || !info || info->pNext || (info->flags&~VK_FENCE_IMPORT_TEMPORARY_BIT) ||
        (info->handleType!=FENCE_SYNC && info->handleType!=FENCE_OPAQUE)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    return import_sync_handle(d,(uintptr_t)info->fence,info->handleType,info->flags,info->fd,FENCE_IMPORT);
}
