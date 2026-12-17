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
#include <sys/ioctl.h>
#include <linux/sync_file.h>
#include <fcntl.h>
#define UML_SYNC_WRAP _IO('U',0xf0)
#define UML_SYNC_UNWRAP _IO('U',0xf1)
static bool require_native_sync(void) {
    const char *value=getenv("UML_SYNC_REQUIRE_NATIVE");
    return value && !strcmp(value,"1");
}
static bool native_sync_file(int fd) {
    struct sync_file_info info={0};
    return !ioctl(fd,SYNC_IOC_FILE_INFO,&info) && info.num_fences>0;
}
/* Wrap before calling vkGet*FdKHR. A failed ioctl must not consume the
 * driver's copy-transferred signal. An old kernel can still use the proxy. */
static int wrap_sync_file(int proxy) {
    int ctl=open("/dev/uml-sync",O_RDWR|O_CLOEXEC);
    if (ctl<0 && !require_native_sync() && (errno==ENOENT || errno==ENODEV || errno==ENXIO)) return proxy;
    int fd=-1;
    if (ctl>=0) {
        fd=ioctl(ctl,UML_SYNC_WRAP,proxy);
        close(ctl);
        if (fd>=0 && (!native_sync_file(fd) || !(fcntl(fd,F_GETFD)&FD_CLOEXEC))) { close(fd); fd=-1; }
    }
    close(proxy);
    return fd;
}
static bool request_sync_file(int fd,const struct ext_ticket *ticket) {
    int proxy=fd;
    if (!sync_socket(fd,false)) {
        if (!native_sync_file(fd)) return false;
        int ctl=open("/dev/uml-sync",O_RDWR|O_CLOEXEC);
        if (ctl<0) return false;
        proxy=ioctl(ctl,UML_SYNC_UNWRAP,fd);
        close(ctl);
        if (proxy<0) return false;
    } else if (require_native_sync()) return false;
    bool sent=sync_socket(proxy,false) && send(proxy,ticket,sizeof(*ticket),MSG_NOSIGNAL)==sizeof(*ticket);
    if (proxy!=fd) close(proxy);
    return sent;
}
static VkResult import_sync_handle(VkDevice d,uintptr_t object,uint32_t handle,uint32_t flags,int fd,uint32_t op) {
    struct sync_import req={.handle=handle,.flags=flags};
    bool sync=handle==(op==FENCE_IMPORT ? (uint32_t)FENCE_SYNC : (uint32_t)SEM_SYNC);
    if (sync) {
        if (!flags || fd< -1) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    } else if (!peek_ticket(fd,&req.ticket,false)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    req.device=object_id((uintptr_t)d,true);
    req.object=object_id(object,false);
    if (sync && fd>=0) {
        /* A sync_file must remain unreadable until completion. Ask the
         * lease to send the native fd directly to this renderer instead. */
        call_host(SYNC_PREPARE);
        output(&req.ticket,sizeof(req.ticket));
        if (!req.ticket.magic) { end_call(); return VK_ERROR_TOO_MANY_OBJECTS; }
        if (!request_sync_file(fd,&req.ticket))
            req.handle=0; /* Cancel the host listener. Never turn a failed send into -1. */
    }
    input(&req,sizeof(req));
    call_host(op);
    VkResult r;
    output(&r,sizeof(r));
    if (!r && fd>=0) close(fd);
    end_call();
    return r;
}
static VkResult import_binary(VkDevice d,const VkImportSemaphoreFdInfoKHR *info) {
    if (!can_share_binary(d) || (info->flags&~VK_SEMAPHORE_IMPORT_TEMPORARY_BIT) ||
        (info->handleType!=SEM_SYNC && info->handleType!=SEM_OPAQUE)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    return import_sync_handle(d,(uintptr_t)info->semaphore,info->handleType,info->flags,info->fd,SYNC_IMPORT);
}
