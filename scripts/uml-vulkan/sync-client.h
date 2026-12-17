/* The abstract socket name only identifies our proxy format and driver.
 * It contains no authority to import. The importer must write to the fd. */
#include <sys/random.h>
static bool sync_socket(int fd,bool create) {
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    socklen_t n=offsetof(struct sockaddr_un,sun_path)+28;
    uint32_t driver=lease_driver();
    if (create) {
        memcpy(addr.sun_path+1,"uml-sf-",7);
        memcpy(addr.sun_path+8,&driver,4);
        return getrandom(addr.sun_path+12,16,0)==16 && !bind(fd,(struct sockaddr *)&addr,n);
    }
    socklen_t size=sizeof(addr);
    return !getsockname(fd,(struct sockaddr *)&addr,&size) && size==n && addr.sun_family==AF_UNIX &&
           !memcmp(addr.sun_path,"\0uml-sf-",8) && !memcmp(addr.sun_path+8,&driver,4);
}
static void binary_properties(VkPhysicalDevice gpu,VkExternalSemaphoreHandleTypeFlagBits type,
                              VkExternalSemaphoreProperties *p) {
    if (!interop_api || (type!=SEM_OPAQUE && type!=SEM_SYNC)) return;
    struct sync_caps caps;
    BEGIN_CALL();
    send_object((uintptr_t)gpu,true);
    call_host(SYNC_CAPS);
    output(&caps,sizeof(caps));
    end_call();
    if (!(caps.handles&type)) return;
    p->externalSemaphoreFeatures=VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT;
    p->compatibleHandleTypes=caps.joint ? caps.handles : type;
    p->exportFromImportedHandleTypes=caps.reexport[type==SEM_SYNC];
}
static bool can_share_binary(VkDevice d) {
    return interop_api && (external_devices[(VK_LOADER_DATA *)d-handles]&UML_EXT_SEMAPHORE);
}
static VkResult import_binary(VkDevice d,const VkImportSemaphoreFdInfoKHR *info) {
    struct sync_import req={.handle=info->handleType,.flags=info->flags};
    if (!can_share_binary(d) || (info->flags&~VK_SEMAPHORE_IMPORT_TEMPORARY_BIT)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (req.handle==SEM_SYNC) {
        if (!req.flags || (info->fd!=-1 && !sync_socket(info->fd,false))) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    } else if (req.handle!=SEM_OPAQUE || !peek_ticket(info->fd,&req.ticket,false)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    req.device=object_id((uintptr_t)d,true);
    req.semaphore=object_id((uintptr_t)info->semaphore,false);
    if (req.handle==SEM_SYNC && info->fd>=0) {
        /* A sync_file proxy must remain unreadable until completion. Ask the
         * lease to send the native fd directly to this renderer instead. */
        call_host(SYNC_PREPARE);
        output(&req.ticket,sizeof(req.ticket));
        if (!req.ticket.magic) { end_call(); return VK_ERROR_TOO_MANY_OBJECTS; }
        if (send(info->fd,&req.ticket,sizeof(req.ticket),MSG_NOSIGNAL)!=sizeof(req.ticket))
            req.handle=0; /* Cancel the host listener. Never turn a failed send into -1. */
    }
    input(&req,sizeof(req));
    call_host(SYNC_IMPORT);
    VkResult r;
    output(&r,sizeof(r));
    if (!r && info->fd>=0) close(info->fd);
    end_call();
    return r;
}
