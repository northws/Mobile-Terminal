/* OPAQUE_FD is an opaque reference, not a Linux dma-buf or sync_file. Each
 * exported descriptor points at a separate vtest connection. MSG_PEEK keeps
 * the ticket intact across dup and SCM_RIGHTS. The last close releases the
 * Android object, even after the exporting Vulkan process has exited. */
static uint32_t external_devices[MAX_OBJECTS];
static bool can_share(VkDevice d) {
    return external_api && (external_devices[(VK_LOADER_DATA *)d-handles] & UML_EXT_MEMORY);
}
static bool external_buffer_allowed(VkDevice d, const VkBufferCreateInfo *ci) {
    const VkExternalMemoryBufferCreateInfo *e = find_next(ci->pNext,VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO);
    if (!e || !e->handleTypes) return true;
    return can_share(d) && !ci->flags && e->handleTypes == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
}
static void external_properties(VkPhysicalDevice gpu, const VkPhysicalDeviceExternalBufferInfo *info,
                                VkExternalBufferProperties *props) {
    props->externalMemoryProperties = (VkExternalMemoryProperties){0};
    if (!external_api || info->flags || !info->usage || info->pNext ||
        info->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT) return;
    BEGIN_CALL();
    send_object((uintptr_t)gpu,true);
    input(&info->usage,sizeof(info->usage));
    call_host(EXT_BUFFER_CAPS);
    output(&props->externalMemoryProperties,sizeof(props->externalMemoryProperties));
    end_call();
}
static uint32_t lease_driver(void) {
    const char *name = getenv("UML_VK_DRIVER");
    return name && !strcmp(name,"turnip") ? UML_TURNIP_MAGIC : UML_ICD_MAGIC;
}
static bool peek_ticket(int fd, struct ext_ticket *ticket, bool opening) {
    int flags = MSG_PEEK | (opening ? MSG_WAITALL : MSG_DONTWAIT);
    return recv(fd,ticket,sizeof(*ticket),flags) == sizeof(*ticket) &&
           ticket->magic == EXT_LEASE && ticket->driver == lease_driver();
}
#include "sync-wire.h"
#include "sync-client.h"
static int open_lease(struct ext_ticket *ticket,bool sync) {
    struct sockaddr_un addr = {.sun_family=AF_UNIX,.sun_path="/tmp/.virgl_test"};
#ifdef UML_ICD_TEST
    const char *path = getenv("UML_TEST_SOCKET");
    if (!path || strlen(path)>=sizeof(addr.sun_path)) return -1;
    strcpy(addr.sun_path,path);
#endif
    int fd = socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if (fd<0) return -1;
    struct timeval timeout = {.tv_sec=3};
    uint32_t hello[] = {UML_ICD_VERSION,lease_driver(),EXT_LEASE,0};
    if ((sync && !sync_socket(fd,true)) || setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)) ||
        setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout)) ||
        connect(fd,(struct sockaddr *)&addr,sizeof(addr)) ||
        send(fd,hello,sizeof(hello),MSG_NOSIGNAL)!=sizeof(hello) || !peek_ticket(fd,ticket,true) ||
        (sync && recv(fd,ticket,sizeof(*ticket),MSG_WAITALL)!=sizeof(*ticket))) {
        close(fd);
        return -1;
    }
    return sync ? wrap_sync_file(fd) : fd;
}
static VkResult export_ticket(VkDevice d, uintptr_t object, uint32_t op, int *fd) {
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct ext_ticket ticket;
    publishing = open_lease(&ticket,op==SYNC_EXPORT || op==FENCE_EXPORT_SYNC);
    if (publishing<0) { end_call(); return VK_ERROR_TOO_MANY_OBJECTS; }
    send_object((uintptr_t)d,true);
    send_object(object,false);
    input(&ticket,sizeof(ticket));
    call_host(op);
    VkResult r;
    output(&r,sizeof(r));
    check_end();
    /* Fail closes both the provisional fd and the renderer connection under
     * the RPC lock. In-flight sliced waits observe lost before retrying. */
    if (r==VK_ERROR_DEVICE_LOST && (op==SYNC_EXPORT || op==FENCE_EXPORT_SYNC)) fail();
    if (r) close(publishing); else *fd=publishing;
    publishing = -1;
    end_call();
    return r;
}
static VkResult wrap_vkGetMemoryFdKHR(VkDevice d, const VkMemoryGetFdInfoKHR *info, int *fd) {
    if (!can_share(d) || !info || !fd || info->pNext || info->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    return export_ticket(d,(uintptr_t)info->memory,EXT_PUBLISH,fd);
}
static bool can_share_timeline(VkDevice d) {
    return timeline_api && (external_devices[(VK_LOADER_DATA *)d-handles] & UML_EXT_SEMAPHORE) &&
           devices[(VK_LOADER_DATA *)d-handles].timeline;
}
static bool external_semaphore_allowed(VkDevice d, const VkSemaphoreCreateInfo *info) {
    const VkExportSemaphoreCreateInfo *ex=find_next(info->pNext,VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO);
    if (!ex || !ex->handleTypes) return true;
    const VkSemaphoreTypeCreateInfo *type=find_next(info->pNext,VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
    if (!type || type->semaphoreType==VK_SEMAPHORE_TYPE_BINARY)
        return can_share_binary(d) && !(ex->handleTypes&~SEM_HANDLES);
    return can_share_timeline(d) && type && type->semaphoreType==VK_SEMAPHORE_TYPE_TIMELINE &&
           ex->handleTypes==VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
}
static VkResult wrap_vkGetSemaphoreFdKHR(VkDevice d,const VkSemaphoreGetFdInfoKHR *info,int *fd) {
    if (!info || !fd || info->pNext) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (info->handleType==SEM_SYNC && can_share_binary(d))
        return export_ticket(d,(uintptr_t)info->semaphore,SYNC_EXPORT,fd);
    if ((!can_share_timeline(d) && !can_share_binary(d)) || info->handleType!=SEM_OPAQUE)
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    return export_ticket(d,(uintptr_t)info->semaphore,EXT_SEM_EXPORT,fd);
}
static VkResult wrap_vkImportSemaphoreFdKHR(VkDevice d,const VkImportSemaphoreFdInfoKHR *info) {
    struct ext_ticket ticket;
    if (!info || info->pNext) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (interop_api) return import_binary(d,info);
    if (!can_share_timeline(d) || info->flags ||
        info->handleType!=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT || !peek_ticket(info->fd,&ticket,false))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    send_object((uintptr_t)d,true);
    send_object((uintptr_t)info->semaphore,false);
    input(&ticket,sizeof(ticket));
    call_host(EXT_SEM_IMPORT);
    VkResult r;
    output(&r,sizeof(r));
    if (!r) close(info->fd);
    end_call();
    return r;
}
static VkResult wrap_vkGetMemoryFdPropertiesKHR(VkDevice d, VkExternalMemoryHandleTypeFlagBits type,
                                                int fd, VkMemoryFdPropertiesKHR *props) {
    /* Vulkan explicitly excludes OPAQUE_FD from this query. */
    (void)d; (void)type; (void)fd; (void)props;
    return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}
static VkResult external_allocate(VkDevice d, const VkMemoryAllocateInfo *info, VkDeviceMemory *out) {
    if (!can_share(d)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    const VkMemoryDedicatedAllocateInfo *ded = NULL;
    const VkExportMemoryAllocateInfo *ex = NULL;
    const VkImportMemoryFdInfoKHR *im = NULL;
    for (const VkBaseInStructure *p=info->pNext; p; p=p->pNext) {
        if (!ded && p->sType==VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO) ded=(const void *)p;
        else if (!ex && p->sType==VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO) ex=(const void *)p;
        else if (!im && p->sType==VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR) im=(const void *)p;
        else return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    bool image=ded && ded->image;
    if ((image && (!interop_api || ded->buffer)) || (!!ex == !!im) ||
        (im ? im->handleType : ex->handleTypes) != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    struct ext_alloc q = {.size=info->allocationSize, .index=info->memoryTypeIndex,
        .buffer=image ? (uintptr_t)ded->image : ded ? (uintptr_t)ded->buffer : 0, .importing=!!im};
    if (im && !peek_ticket(im->fd,&q.ticket,false)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    q.device = object_id((uintptr_t)d,true);
    input(&q,sizeof(q));
    call_host(image ? EXT_IMAGE_ALLOC : EXT_ALLOC);
    VkResult r;
    output(&r,sizeof(r));
    if (!r) {
        output_objects(out,1,T_VkDeviceMemory,false);
        if (im) close(im->fd);
    }
    end_call();
    return r;
}
