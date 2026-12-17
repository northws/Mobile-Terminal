static struct sync_caps fence_caps(VkPhysicalDevice gpu,uint32_t n,const VkExtensionProperties *props) {
    struct sync_caps caps={0};
    if (!interop_api) return caps;
    uint32_t i=0;
    while (i<n && strcmp(props[i].extensionName,VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME)) ++i;
    if (i==n) return caps;
    uint32_t joint=FENCE_HANDLES;
    for (i=0;i<2;++i) {
        VkPhysicalDeviceExternalFenceInfo q={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,
            .handleType=i ? FENCE_SYNC : FENCE_OPAQUE};
        VkExternalFenceProperties p={.sType=VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES};
        DRIVER(vkGetPhysicalDeviceExternalFenceProperties)(gpu,&q,&p);
        if (p.externalFenceFeatures!=(VK_EXTERNAL_FENCE_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT)
            || !(p.compatibleHandleTypes&q.handleType)) continue;
        caps.handles|=q.handleType;
        caps.reexport[i]=p.exportFromImportedHandleTypes;
        joint&=p.compatibleHandleTypes;
    }
    caps.reexport[0]&=caps.handles;
    caps.reexport[1]&=caps.handles;
    caps.joint=joint==FENCE_HANDLES && caps.handles==FENCE_HANDLES;
    return caps;
}
static struct sync_caps native_fence_caps(VkPhysicalDevice gpu) {
    VkExtensionProperties props[512];
    uint32_t n=512;
    if (DRIVER(vkEnumerateDeviceExtensionProperties)(gpu,NULL,&n,props)) return (struct sync_caps){0};
    return fence_caps(gpu,n,props);
}
static VkResult prepare_fence_export(struct object *dev,VkFenceCreateInfo *ci,uint32_t flags) {
    if (!flags || (flags&~dev->native_fence) || (flags==FENCE_HANDLES && !dev->joint_fence))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkExportFenceCreateInfo *ex=alloc_zero(sizeof(*ex));
    *ex=(VkExportFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,.handleTypes=flags,.pNext=ci->pNext};
    ci->pNext=ex;
    return VK_SUCCESS;
}
static void output_fence(VkFence fence,uint32_t exportable,VkDevice d) {
    uint64_t id=store((uintptr_t)fence,T_VkFence);
    if (id) {
        table[id].owner=(uintptr_t)d;
        table[id].native_fence=exportable;
    }
    output(&id,sizeof(id));
}
/* Qualcomm's Android driver can leave the source signaled after a
 * copy-transference export. For private SYNC_FD-only payloads swap in a
 * fresh fence, never reset a potentially pending submission. Keep ownership
 * of the returned fd until the old submission completes. The lease owns a
 * separate reference received via SCM_RIGHTS. */
struct exported_fence { VkDevice device; VkFence fence; int fd; };
static struct exported_fence retired[32];
static struct exported_fence *collect_exported_fences(VkDevice d,bool destroying) {
    if (!d) return NULL;
    struct exported_fence *slot=NULL;
    for (size_t i=0;i<sizeof(retired)/sizeof(*retired);++i) {
        struct exported_fence *e=&retired[i];
        if (e->device==d) {
            struct pollfd p={e->fd,POLLIN,0};
            /* vkDestroyDevice requires the application to finish all work. */
            if (!destroying && (poll(&p,1,0)!=1 || !(p.revents&POLLIN))) continue;
            DRIVER(vkDestroyFence)(d,e->fence,NULL);
            close(e->fd);
            *e=(struct exported_fence){0};
        }
        if (!e->device) slot=e;
    }
    return slot;
}
static bool replace_exported_fence(struct object *dev,struct object *obj) {
    if (turnip || dev->native_fence!=FENCE_SYNC || obj->temporary_fence) return false;
    VkPhysicalDeviceProperties props;
    DRIVER(vkGetPhysicalDeviceProperties)(dev->gpu,&props);
    return props.vendorID==0x5143 && props.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
}
static VkResult publish_fence(struct object *dev,struct object *obj,const struct ext_ticket *t,uint32_t type) {
    if (!(dev->native_fence&type) || obj->owner!=dev->handle || !(obj->native_fence&type))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    PFN_vkGetFenceFdKHR get=EXT_PROC(d,vkGetFenceFdKHR);
    if (!get) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkFenceGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
        .fence=(VkFence)obj->handle,.handleType=type};
    struct native_lease l={.meta=lease_meta(dev,0,0,false),.fd=-1};
    struct exported_fence *slot=NULL;
    VkFence replacement=VK_NULL_HANDLE;
    if (type==FENCE_SYNC && replace_exported_fence(dev,obj)) {
        slot=collect_exported_fences(d,false);
        if (!slot) return VK_ERROR_TOO_MANY_OBJECTS;
        VkExportFenceCreateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,.handleTypes=FENCE_SYNC};
        VkFenceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,.pNext=&ex};
        VkResult r=DRIVER(vkCreateFence)(d,&ci,NULL,&replacement);
        if (r) return r;
    }
    int s=-1;
    if (type==FENCE_SYNC && (s=lease_begin(t,LEASE_RESERVE_SYNC))<0) {
        if (replacement) DRIVER(vkDestroyFence)(d,replacement,NULL);
        return VK_ERROR_TOO_MANY_OBJECTS;
    }
    VkResult r=get(d,&info,&l.fd);
    if (r) {
        if (s>=0) close(s);
        if (replacement) DRIVER(vkDestroyFence)(d,replacement,NULL);
        return r;
    }
    /* A sync_file can be shared between semaphore and fence APIs. Opaque
     * payloads must match the exact native object type on both sides. */
    if (type==FENCE_SYNC) {
        obj->temporary_fence=false;
        r=commit_sync_export(s,&l);
    } else {
        l.meta.type=EXT_FENCE;
        if (!lease_exchange(t,&l,true)) r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    }
    if (replacement) {
        obj->handle=(uintptr_t)replacement;
        if (l.fd<0) DRIVER(vkDestroyFence)(d,info.fence,NULL);
        else {
            *slot=(struct exported_fence){d,info.fence,l.fd};
            l.fd=-1;
            collect_exported_fences(d,false);
        }
    }
    lease_close(&l);
    return r;
}
static VkResult receive_fence(struct object *dev,struct object *obj,const struct sync_import *req) {
    uint32_t type=req->handle;
    if ((type!=FENCE_OPAQUE && type!=FENCE_SYNC) || !(dev->native_fence&type) || obj->owner!=dev->handle ||
        (req->flags&~VK_FENCE_IMPORT_TEMPORARY_BIT) || (type==FENCE_SYNC && !req->flags))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    PFN_vkImportFenceFdKHR import=EXT_PROC(d,vkImportFenceFdKHR);
    if (!import) return VK_ERROR_EXTENSION_NOT_PRESENT;
    struct native_lease l={.fd=-1};
    VkResult r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (resolve_sync_handle(dev,req,type==FENCE_OPAQUE ? EXT_FENCE : EXT_SYNC,&l)) {
        VkImportFenceFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_FENCE_FD_INFO_KHR,
            .fence=(VkFence)obj->handle,.handleType=type,.flags=req->flags,.fd=l.fd};
        r=import(d,&info);
        if (!r) {
            l.fd=-1;
            obj->temporary_fence=!!(req->flags&VK_FENCE_IMPORT_TEMPORARY_BIT);
        }
    }
    lease_close(&l);
    return r;
}
static void fence_dispatch(uint32_t op) {
    if (!interop_api) fail();
    if (op==FENCE_CAPS) {
        uint64_t id;
        input(&id,8); check_end();
        struct sync_caps caps=native_fence_caps((VkPhysicalDevice)lookup(id,T_VkPhysicalDevice)->handle);
        output(&caps,sizeof(caps));
    } else if (op==FENCE_IMPORT) {
        struct sync_import q;
        input(&q,sizeof(q)); check_end();
        VkResult r=receive_fence(lookup(q.device,T_VkDevice),lookup(q.object,T_VkFence),&q);
        sync_cancel();
        output(&r,sizeof(r));
    } else {
        uint64_t dev,fence;
        struct ext_ticket ticket;
        input(&dev,8); input(&fence,8); input(&ticket,sizeof(ticket)); check_end();
        VkResult r=publish_fence(lookup(dev,T_VkDevice),lookup(fence,T_VkFence),&ticket,
            op==FENCE_EXPORT_SYNC ? FENCE_SYNC : FENCE_OPAQUE);
        output(&r,sizeof(r));
    }
}
