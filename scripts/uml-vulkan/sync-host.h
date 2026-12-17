#include <sys/ioctl.h>
#include <linux/sync_file.h>
/* A failed fence is readable too. Only acknowledge a completed submission.
 * EOF propagates an error to /dev/uml-sync without fabricating a signal. */
static bool sync_file_succeeded(int fd) {
    struct sync_file_info info={0};
    int r;
    do { r=ioctl(fd,SYNC_IOC_FILE_INFO,&info); } while (r<0 && errno==EINTR);
    return !r && info.status>0;
}
/* The lease remains alive while any guest process holds this sync reference.
 * Publishing and importing use separate sockets. Only completion writes a
 * byte to the guest, so poll(POLLIN) works even before a Vulkan import. */
static void serve_sync(struct native_lease *l,uint32_t driver) {
    bool notified=false;
    struct ext_ticket ticket;
    size_t used=0;
    for (;;) {
        struct pollfd fds[]={{stream,POLLIN,0},{notified ? -1 : l->fd,POLLIN,0}};
        int n=poll(fds,2,(!notified && l->fd<0) ? 0 : -1);
        if (n<0 && errno==EINTR) continue;
        if (n<0 || (fds[0].revents & (POLLERR|POLLHUP|POLLNVAL))) return;
        if (!notified && (l->fd<0 || (fds[1].revents&POLLIN))) {
            if (l->fd>=0 && !sync_file_succeeded(l->fd)) return;
            if (send(stream,"\1",1,MSG_NOSIGNAL)!=1) return;
            notified=true;
        } else if (fds[1].revents) return;
        if (!(fds[0].revents&POLLIN)) continue;
        ssize_t got=recv(stream,(uint8_t *)&ticket+used,sizeof(ticket)-used,0);
        if (got<=0) return;
        used+=got;
        if (used!=sizeof(ticket)) continue;
        used=0;
        if (ticket.magic!=SYNC_PREPARE || ticket.driver!=driver) return;
        int s=lease_socket(&ticket,false);
        if (s<0) continue;
        if (send(s,&ticket,sizeof(ticket),MSG_NOSIGNAL)==sizeof(ticket)) (void)lease_io(s,l,true);
        close(s);
    }
}
/* One renderer serializes its RPCs. Only one callback may be pending and
 * none can outlive this process. A distinct socket namespace prevents a
 * challenge being used as a normal memory/semaphore lease. */
static int sync_listener=-1;
static struct ext_ticket sync_challenge;
static void sync_cancel(void) {
    if (sync_listener>=0) close(sync_listener);
    sync_listener=-1;
    sync_challenge=(struct ext_ticket){0};
}
static void sync_prepare(void) {
    sync_cancel();
    sync_challenge.magic=SYNC_PREPARE;
    sync_challenge.driver=turnip ? UML_TURNIP_MAGIC : UML_ICD_MAGIC;
    if (getrandom(sync_challenge.key,sizeof(sync_challenge.key),0)!=sizeof(sync_challenge.key) ||
        (sync_listener=lease_socket(&sync_challenge,true))<0) sync_cancel();
}
static bool sync_receive(const struct ext_ticket *t,struct native_lease *l) {
    if (sync_listener<0 || memcmp(t,&sync_challenge,sizeof(*t))) return false;
    struct pollfd p={sync_listener,POLLIN,0};
    if (poll(&p,1,2500)!=1 || !(p.revents&POLLIN)) return false;
    int s=accept(sync_listener,NULL,NULL);
    if (s<0) return false;
    struct ext_ticket reply;
    bool ok=local_peer(s) && recv(s,&reply,sizeof(reply),MSG_WAITALL)==sizeof(reply) &&
            !memcmp(t,&reply,sizeof(reply)) && lease_io(s,l,false);
    close(s);
    return ok;
}
/* Advertise only native binary types with both transfer directions. Do not
 * derive them from timeline support or from the presence of Android WSI. */
static struct sync_caps binary_caps(VkPhysicalDevice gpu,uint32_t n,const VkExtensionProperties *props) {
    struct sync_caps caps={0};
    if (!interop_api) return caps;
    uint32_t i=0;
    while (i<n && strcmp(props[i].extensionName,VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) ++i;
    if (i==n) return caps;
    uint32_t joint=SEM_HANDLES;
    for (i=0;i<2;++i) {
        VkPhysicalDeviceExternalSemaphoreInfo q={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .handleType=i ? SEM_SYNC : SEM_OPAQUE};
        VkExternalSemaphoreProperties p={.sType=VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        DRIVER(vkGetPhysicalDeviceExternalSemaphoreProperties)(gpu,&q,&p);
        if (p.externalSemaphoreFeatures!=(VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)
            || !(p.compatibleHandleTypes&q.handleType)) continue;
        caps.handles|=q.handleType;
        caps.reexport[i]=p.exportFromImportedHandleTypes;
        joint&=p.compatibleHandleTypes;
    }
    caps.reexport[0]&=caps.handles;
    caps.reexport[1]&=caps.handles;
    caps.joint=joint==SEM_HANDLES && caps.handles==SEM_HANDLES;
    return caps;
}
static struct sync_caps native_caps(VkPhysicalDevice gpu) {
    VkExtensionProperties props[512];
    uint32_t n=512;
    if (DRIVER(vkEnumerateDeviceExtensionProperties)(gpu,NULL,&n,props)) return (struct sync_caps){0};
    return binary_caps(gpu,n,props);
}
static VkResult prepare_export(struct object *dev,VkSemaphoreCreateInfo *ci,uint32_t flags) {
    const VkSemaphoreTypeCreateInfo *type=ci->pNext;
    if (!dev->external_sem || !flags) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (type && type->semaphoreType==VK_SEMAPHORE_TYPE_TIMELINE)
        return flags==SEM_OPAQUE ? VK_SUCCESS : VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if ((flags&~dev->native_sem) || (flags==SEM_HANDLES && !dev->joint_sem)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkExportSemaphoreCreateInfo *ex=alloc_zero(sizeof(*ex));
    *ex=(VkExportSemaphoreCreateInfo){.sType=VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,.handleTypes=flags,.pNext=ci->pNext};
    ci->pNext=ex;
    return VK_SUCCESS;
}
static VkResult publish_binary(struct object *dev,struct object *obj,const struct ext_ticket *t,uint32_t type) {
    if (!(dev->native_sem&type) || obj->timeline || obj->owner!=dev->handle || !(obj->external_sem&type))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    PFN_vkGetSemaphoreFdKHR get=EXT_PROC(d,vkGetSemaphoreFdKHR);
    if (!get) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkSemaphoreGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore=(VkSemaphore)obj->handle,.handleType=type};
    struct native_lease l={.meta=lease_meta(dev,0,0,false),.fd=-1};
    int s=-1;
    if (type==SEM_SYNC && (s=lease_begin(t,LEASE_RESERVE_SYNC))<0) return VK_ERROR_TOO_MANY_OBJECTS;
    VkResult r=get(d,&info,&l.fd);
    if (r) { if (s>=0) close(s); return r; }
    if (type==SEM_SYNC) r=commit_sync_export(s,&l);
    else {
        l.meta.type=EXT_BINARY;
        if (!lease_exchange(t,&l,true)) r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    }
    lease_close(&l);
    return r;
}
static bool resolve_sync_handle(struct object *dev,const struct sync_import *req,uint32_t kind,struct native_lease *l) {
    struct lease_metadata expected=lease_meta(dev,0,0,false);
    expected.type=kind;
    if (kind!=EXT_SYNC) {
        if (!lease_exchange(&req->ticket,l,false)) return false;
    } else if (req->ticket.magic) {
        if (!sync_receive(&req->ticket,l)) return false;
        if (l->fd<0) expected.type=EXT_SIGNALED;
    } else return true; /* Vulkan defines fd == -1 as already signaled. */
    return !memcmp(&expected,&l->meta,sizeof(expected));
}
static VkResult receive_binary(struct object *dev,struct object *obj,const struct sync_import *req) {
    uint32_t type=req->handle;
    if ((type!=SEM_OPAQUE && type!=SEM_SYNC) || !(dev->native_sem&type) || obj->timeline || obj->owner!=dev->handle ||
        (req->flags&~VK_SEMAPHORE_IMPORT_TEMPORARY_BIT) || (type==SEM_SYNC && !req->flags))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    PFN_vkImportSemaphoreFdKHR import=EXT_PROC(d,vkImportSemaphoreFdKHR);
    if (!import) return VK_ERROR_EXTENSION_NOT_PRESENT;
    struct native_lease l={.fd=-1};
    VkResult r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (!resolve_sync_handle(dev,req,type==SEM_OPAQUE ? EXT_BINARY : EXT_SYNC,&l)) goto out;
    VkImportSemaphoreFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore=(VkSemaphore)obj->handle,.handleType=type,.flags=req->flags,.fd=l.fd};
    r=import(d,&info);
    if (!r) l.fd=-1;
out:
    lease_close(&l);
    return r;
}
static VkResult exchange_counter(struct object *dev,struct object *obj,const struct ext_ticket *t,bool exporting);
static void sync_dispatch(uint32_t op) {
    if (!interop_api) fail();
    if (op==SYNC_CAPS) {
        uint64_t id;
        input(&id,8); check_end();
        struct sync_caps caps=native_caps((VkPhysicalDevice)lookup(id,T_VkPhysicalDevice)->handle);
        output(&caps,sizeof(caps));
    } else if (op==SYNC_PREPARE) {
        check_end(); sync_prepare(); output(&sync_challenge,sizeof(sync_challenge));
    } else if (op==SYNC_EXPORT) {
        uint64_t dev,sem;
        struct ext_ticket ticket;
        input(&dev,8); input(&sem,8); input(&ticket,sizeof(ticket)); check_end();
        VkResult r=publish_binary(lookup(dev,T_VkDevice),lookup(sem,T_VkSemaphore),&ticket,SEM_SYNC);
        output(&r,sizeof(r));
    } else {
        struct sync_import q;
        input(&q,sizeof(q)); check_end();
        struct object *dev=lookup(q.device,T_VkDevice),*obj=lookup(q.object,T_VkSemaphore);
        VkResult r=obj->timeline && q.handle==SEM_OPAQUE && !q.flags ? exchange_counter(dev,obj,&q.ticket,false) :
            receive_binary(dev,obj,&q);
        sync_cancel();
        output(&r,sizeof(r));
    }
}
