/* A vtest worker owns an exported handle until the last guest reference
 * disappears. All native descriptor transfers stay between local renderer
 * processes. The guest never provides a native fd or a gralloc handle. */
#include <sys/un.h>
#include <sys/time.h>
#include <sys/random.h>
#include <poll.h>
#include <fcntl.h>
#define EXT_COUNTER 0x80000000u
#define EXT_BINARY 0x80000001u
#define EXT_SYNC 0x80000002u
#define EXT_SIGNALED 0x80000003u
#define EXT_FENCE 0x80000004u
#define EXT_FD VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
#ifdef __ANDROID__
#define EXT_AHB VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID
#endif
struct lease_metadata {
    uint8_t device[VK_UUID_SIZE], driver[VK_UUID_SIZE];
    uint64_t size;
    uint32_t type, index, dedicated, reserved;
    struct ext_image_desc image;
};
struct native_lease {
    struct lease_metadata meta;
    int fd;
#ifdef __ANDROID__
    AHardwareBuffer *ahb;
#endif
};
struct lease_request { struct ext_ticket ticket; uint32_t publish; };
/* Local renderer-to-lease requests only. The guest wire format is unchanged. */
enum { LEASE_READ, LEASE_PUBLISH, LEASE_RESERVE_SYNC };
static bool sync_export_lost;
static bool lease_bytes(int s,void *data,size_t size,bool sending) {
    uint8_t *p=data;
    while (size) {
        ssize_t n=sending ? send(s,p,size,MSG_NOSIGNAL) : recv(s,p,size,0);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return false;
        p+=n;
        size-=n;
    }
    return true;
}
static void lease_close(struct native_lease *l) {
    if (l->fd>=0) close(l->fd);
#ifdef __ANDROID__
    if (l->ahb) AHardwareBuffer_release(l->ahb);
#endif
    *l = (struct native_lease){.fd=-1};
}
static bool lease_io(int s, struct native_lease *l, bool sending) {
    if (!lease_bytes(s,&l->meta,sizeof(l->meta),sending)) return false;
#ifdef __ANDROID__
    if (l->meta.type==EXT_AHB)
        return sending ? !AHardwareBuffer_sendHandleToUnixSocket(l->ahb,s) :
                         !AHardwareBuffer_recvHandleFromUnixSocket(s,&l->ahb);
#endif
    if (l->meta.type==EXT_SIGNALED) return true;
    if (l->meta.type!=EXT_FD && l->meta.type!=EXT_COUNTER &&
        l->meta.type!=EXT_SYNC && l->meta.type!=EXT_BINARY && l->meta.type!=EXT_FENCE) return false;
    union { struct cmsghdr align; uint8_t bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    uint8_t tag=1;
    struct iovec io={&tag,1};
    struct msghdr msg={.msg_iov=&io, .msg_iovlen=1, .msg_control=control.bytes, .msg_controllen=sizeof(control.bytes)};
    if (sending) {
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        c->cmsg_level=SOL_SOCKET;
        c->cmsg_type=SCM_RIGHTS;
        c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&l->fd,sizeof(l->fd));
        ssize_t n;
        do { n=sendmsg(s,&msg,MSG_NOSIGNAL); } while (n<0 && errno==EINTR);
        return n==1;
    }
    ssize_t n;
    do { n=recvmsg(s,&msg,MSG_CMSG_CLOEXEC); } while (n<0 && errno==EINTR);
    if (n!=1) return false;
    struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
    if (!c || c->cmsg_level!=SOL_SOCKET || c->cmsg_type!=SCM_RIGHTS || c->cmsg_len<CMSG_LEN(sizeof(int))) return false;
    memcpy(&l->fd,CMSG_DATA(c),sizeof(l->fd));
    for (size_t i=sizeof(int); i+sizeof(int)<=c->cmsg_len-CMSG_LEN(0); i+=sizeof(int)) {
        int extra;
        memcpy(&extra,(const uint8_t *)CMSG_DATA(c)+i,sizeof(extra));
        close(extra);
    }
    return c->cmsg_len==CMSG_LEN(sizeof(int)) && !(msg.msg_flags&MSG_CTRUNC);
}
static bool local_peer(int s) {
    struct { pid_t pid; uid_t uid; gid_t gid; } cred;
    socklen_t length=sizeof(cred);
    struct timeval timeout={.tv_sec=2};
    return !getsockopt(s,SOL_SOCKET,SO_PEERCRED,&cred,&length) && length==sizeof(cred) && cred.uid==geteuid() &&
           !setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)) &&
           !setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
}
static int lease_socket(const struct ext_ticket *ticket, bool serving) {
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    /* Only the first half of the random key is part of the address. */
    memcpy(addr.sun_path+1,ticket->magic==SYNC_PREPARE ? "uml-vs-" : "uml-vk-",7);
    memcpy(addr.sun_path+8,ticket->key,16);
    socklen_t n=offsetof(struct sockaddr_un,sun_path)+24;
    int s=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if (s<0) return -1;
    /* Bound connect() as well when the lease backlog is full. */
    struct timeval timeout={.tv_sec=2};
    if (serving ? bind(s,(struct sockaddr *)&addr,n) || listen(s,4) :
                  setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout)) ||
                  connect(s,(struct sockaddr *)&addr,n) || !local_peer(s)) {
        close(s);
        return -1;
    }
    return s;
}
static void serve_sync(struct native_lease *l,uint32_t driver);
static void external_lease(uint32_t driver) {
    struct ext_ticket ticket={.magic=EXT_LEASE,.driver=driver};
    if (getrandom(ticket.key,sizeof(ticket.key),0)!=sizeof(ticket.key)) return;
    int listener=lease_socket(&ticket,true);
    if (listener<0) return;
    transfer(&ticket,sizeof(ticket),true);
    struct native_lease l={.fd=-1};
    bool ready=false;
    for (;;) {
        struct pollfd fds[]={{stream,POLLIN,0},{listener,POLLIN,0}};
        int n=poll(fds,2,ready ? -1 : 10000);
        if (n<0 && errno==EINTR) continue;
        if (n<=0 || fds[0].revents || !(fds[1].revents&POLLIN)) break;
        int s=accept(listener,NULL,NULL);
        if (s<0) continue;
        struct lease_request request;
        if (local_peer(s) && lease_bytes(s,&request,sizeof(request),false) &&
            !memcmp(&ticket,&request.ticket,sizeof(ticket))) {
            if ((request.publish==LEASE_PUBLISH || request.publish==LEASE_RESERVE_SYNC) && !ready) {
                bool reserve=request.publish==LEASE_RESERVE_SYNC;
                uint8_t ok=1;
                ready=(!reserve || lease_bytes(s,&ok,1,true)) && lease_io(s,&l,false) &&
                    (!reserve || l.meta.type==EXT_SYNC || l.meta.type==EXT_SIGNALED);
                if (!ready) lease_close(&l);
                ok=ready;
                if (!lease_bytes(s,&ok,1,true) && reserve) { close(s); break; }
            } else if (request.publish==LEASE_READ && ready) (void)lease_io(s,&l,true);
        }
        close(s);
        if (ready && (l.meta.type==EXT_SYNC || l.meta.type==EXT_SIGNALED)) {
            serve_sync(&l,driver);
            break;
        }
    }
    lease_close(&l);
    close(listener);
}
static int lease_begin(const struct ext_ticket *t,unsigned operation) {
    if (t->magic!=EXT_LEASE || t->driver!=(turnip ? UML_TURNIP_MAGIC : UML_ICD_MAGIC)) return -1;
    int s=lease_socket(t,false);
    if (s<0) return -1;
    struct lease_request request={*t,operation};
    uint8_t ready=0;
    if (!lease_bytes(s,&request,sizeof(request),true) ||
        (operation==LEASE_RESERVE_SYNC && (!lease_bytes(s,&ready,1,false) || ready!=1))) {
        close(s);
        return -1;
    }
    return s;
}
static bool lease_finish(int s,struct native_lease *l,bool publish) {
    if (s<0) return false;
    uint8_t ok=0;
    bool valid=lease_io(s,l,publish) && (!publish || (lease_bytes(s,&ok,1,false) && ok==1));
    close(s);
    return valid;
}
static bool lease_exchange(const struct ext_ticket *t, struct native_lease *l, bool publish) {
    return lease_finish(lease_begin(t,publish ? LEASE_PUBLISH : LEASE_READ),l,publish);
}
/* After vkGet*FdKHR transfers a signal there is no safe rollback. A missing
 * commit ACK must terminate the renderer after its DEVICE_LOST reply. */
static VkResult commit_sync_export(int s,struct native_lease *l) {
    l->meta.type=l->fd<0 ? EXT_SIGNALED : EXT_SYNC;
    if (lease_finish(s,l,true)) return VK_SUCCESS;
    sync_export_lost=true;
    return VK_ERROR_DEVICE_LOST;
}
static bool external_usage(VkPhysicalDevice gpu, VkExternalMemoryHandleTypeFlagBits type, VkBufferUsageFlags usage) {
    if (!type || !usage) return false;
    VkPhysicalDeviceExternalBufferInfo info={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
        .handleType=type,.usage=usage};
    VkExternalBufferProperties props={.sType=VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    DRIVER(vkGetPhysicalDeviceExternalBufferProperties)(gpu,&info,&props);
    return props.externalMemoryProperties.externalMemoryFeatures ==
        (VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT);
}
static VkExternalMemoryHandleTypeFlagBits external_type(VkPhysicalDevice gpu, uint32_t n, const VkExtensionProperties *props) {
    bool fd=false;
#ifdef __ANDROID__
    bool ahb=false, foreign=false;
#endif
    for (uint32_t i=0; i<n; ++i) {
        const char *name=props[i].extensionName;
        fd |= !strcmp(name,VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
#ifdef __ANDROID__
        ahb |= !strcmp(name,VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME);
        foreign |= !strcmp(name,VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
#endif
    }
    const VkBufferUsageFlags use=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
#ifdef __ANDROID__
    if (ahb && foreign && external_usage(gpu,EXT_AHB,use)) return EXT_AHB;
#endif
    return fd && external_usage(gpu,EXT_FD,use) ? EXT_FD : 0;
}
static VkExternalMemoryHandleTypeFlagBits external_driver(VkPhysicalDevice gpu) {
    VkExtensionProperties props[512];
    uint32_t n=512;
    if (DRIVER(vkEnumerateDeviceExtensionProperties)(gpu,NULL,&n,props)) return 0;
    return external_type(gpu,n,props);
}
static struct sync_caps native_caps(VkPhysicalDevice gpu);
static struct sync_caps native_fence_caps(VkPhysicalDevice gpu);
static VkResult create_external_device(VkPhysicalDevice gpu, VkDeviceCreateInfo *info,
                                     const VkAllocationCallbacks *allocator, VkDevice *out,
                                     bool external, VkExternalMemoryHandleTypeFlagBits *type,
                                     bool sem,struct sync_caps *caps,bool fence,struct sync_caps *fcaps) {
    if (sem && interop_api) *caps=native_caps(gpu);
    if (fence && (!interop_api || !(*fcaps=native_fence_caps(gpu)).handles)) return VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!external && !caps->handles && !fence) return create_device(gpu,info,allocator,out);
    if (external && (!copy_aware || !(*type=external_driver(gpu)))) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const char *names[16];
    uint32_t n=0;
    if (info->enabledExtensionCount>12) fail();
    if (fence) names[n++]=VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME;
    if (caps->handles) names[n++]=VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
#ifdef __ANDROID__
    if (*type==EXT_AHB) {
        names[n++]=VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME;
        names[n++]=VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME;
    } else
#endif
    if (external) names[n++]=VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
    for (uint32_t i=0; i<info->enabledExtensionCount; ++i) {
        uint32_t j=0;
        while (j<n && strcmp(names[j],info->ppEnabledExtensionNames[i])) ++j;
        if (j==n) names[n++]=info->ppEnabledExtensionNames[i];
    }
    VkDeviceCreateInfo copy=*info;
    copy.ppEnabledExtensionNames=names;
    copy.enabledExtensionCount=n;
    return create_device(gpu,&copy,allocator,out);
}
static void receive_external_buffer(VkDevice d,VkBufferCreateInfo *ci) {
    if (incoming.pos==incoming.len) return;
    uint64_t id;
    input(&id,sizeof(id));
    struct object *dev=lookup(id,T_VkDevice);
    if (!copy_aware || !dev->external || dev->handle!=(uintptr_t)d || ci->flags) fail();
    VkExternalMemoryBufferCreateInfo *ext=alloc_zero(sizeof(*ext));
    *ext=(VkExternalMemoryBufferCreateInfo){.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes=dev->external,.pNext=ci->pNext};
    ci->pNext=ext;
}
static struct lease_metadata lease_meta(struct object *dev, uint64_t size, uint32_t index, bool dedicated) {
    VkPhysicalDeviceIDProperties id={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 props={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&id};
    DRIVER(vkGetPhysicalDeviceProperties2)(dev->gpu,&props);
    struct lease_metadata m={.size=size,.index=index,.type=dev->external,.dedicated=dedicated};
    memcpy(m.device,id.deviceUUID,VK_UUID_SIZE);
    memcpy(m.driver,id.driverUUID,VK_UUID_SIZE);
    return m;
}
#define EXT_PROC(d,name) ((PFN_##name)DRIVER(vkGetDeviceProcAddr)(d,#name))
#include "sync-host.h"
#include "fence-host.h"
static VkResult lease_allocate(struct object *dev,const struct ext_alloc *q,VkDeviceMemory *memory) {
    if (!dev->external || !q->size || q->index>=VK_MAX_MEMORY_TYPES || q->importing>1) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    VkMemoryDedicatedAllocateInfo ded={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    if (q->buffer) ded.buffer=(VkBuffer)lookup(q->buffer,T_VkBuffer)->handle;
    VkExportMemoryAllocateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
        .handleTypes=dev->external,.pNext=q->buffer ? &ded : NULL};
    VkMemoryAllocateInfo info={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&ex,
        .allocationSize=q->size,.memoryTypeIndex=q->index};
    if (!q->importing) return DRIVER(vkAllocateMemory)(d,&info,NULL,memory);
    struct native_lease l={.fd=-1};
    struct lease_metadata expected=lease_meta(dev,q->size,q->index,!!q->buffer);
    VkResult r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (lease_exchange(&q->ticket,&l,false) && !memcmp(&l.meta,&expected,sizeof(expected))) {
        VkImportMemoryFdInfoKHR fd={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
            .pNext=ex.pNext,.handleType=EXT_FD,.fd=l.fd};
        info.pNext=&fd;
#ifdef __ANDROID__
        VkImportAndroidHardwareBufferInfoANDROID ahb={.sType=VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
            .pNext=ex.pNext,.buffer=l.ahb};
        if (dev->external==EXT_AHB) info.pNext=&ahb;
#endif
        r=DRIVER(vkAllocateMemory)(d,&info,NULL,memory);
        if (!r) l.fd=-1; /* Native fd ownership was transferred to Vulkan. */
    }
    lease_close(&l);
    return r;
}
static VkResult lease_publish(struct object *dev, uint64_t owner, struct object *mem,const struct ext_ticket *t) {
    if (!dev->external || !mem->external || mem->owner!=owner) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    VkDeviceMemory memory=(VkDeviceMemory)mem->handle;
    struct native_lease l={.fd=-1,.meta=lease_meta(dev,mem->allocation,mem->external_index,mem->external_dedicated)};
    VkResult r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
#ifdef __ANDROID__
    if (mem->shared_ahb) {
        l.ahb=mem->shared_ahb;
        AHardwareBuffer_acquire(l.ahb);
        r=VK_SUCCESS;
    } else if (dev->external==EXT_AHB) {
        VkMemoryGetAndroidHardwareBufferInfoANDROID info={.sType=VK_STRUCTURE_TYPE_MEMORY_GET_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,.memory=memory};
        PFN_vkGetMemoryAndroidHardwareBufferANDROID get=EXT_PROC(d,vkGetMemoryAndroidHardwareBufferANDROID);
        if (get) r=get(d,&info,&l.ahb);
    } else
#endif
    {
        VkMemoryGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,.memory=memory,.handleType=EXT_FD};
        PFN_vkGetMemoryFdKHR get=EXT_PROC(d,vkGetMemoryFdKHR);
        if (get) r=get(d,&info,&l.fd);
    }
    l.meta.image=mem->image_desc;
    if (!r && !lease_exchange(t,&l,true)) r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    lease_close(&l);
    return r;
}
/* A timeline payload is a monotonically increasing counter. Mirror native
 * Vulkan completion into an Android-only shared page. The other renderer
 * signals its native timeline from a helper thread, including while the RPC
 * thread is waiting inside the driver. No polling is sent over the network. */
#include <sys/mman.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <pthread.h>
#include <time.h>
#ifdef __ANDROID__
#include <android/sharedmem.h>
#endif
struct counter_page { uint64_t value; uint32_t epoch, reserved; };
struct counter {
    uintptr_t id;
    VkDevice device;
    VkSemaphore semaphore;
    PFN_vkGetSemaphoreCounterValue get;
    PFN_vkSignalSemaphore signal;
    pthread_t worker;
    pthread_mutex_t mutex;
    struct counter_page *page;
    uint64_t pending;
    int fd;
    bool stop;
};
static struct counter counters[16];
static struct counter *find_counter(uintptr_t id) {
    for (size_t i=0;i<sizeof(counters)/sizeof(counters[0]);++i) if (counters[i].id==id) return &counters[i];
    return NULL;
}
/* Use process-shared futexes. Keep the epoch separate from the 64-bit value
 * so signalling a jump of 2^32 cannot leave a waiter asleep. */
static void wake_counter(struct counter *c) {
    __atomic_add_fetch(&c->page->epoch,1,__ATOMIC_RELEASE);
    (void)syscall(SYS_futex,&c->page->epoch,FUTEX_WAKE,INT32_MAX,NULL,NULL,0);
}
static void arm_counter(VkSemaphore sem,uint64_t target) {
    for (size_t i=0;i<sizeof(counters)/sizeof(counters[0]);++i) {
        struct counter *c=&counters[i];
        if (!c->id || c->semaphore!=sem) continue;
        __atomic_store_n(&c->pending,target,__ATOMIC_RELEASE);
        wake_counter(c);
    }
}
static void arm_submits(const VkSubmitInfo *s,uint32_t n) {
    for (uint32_t i=0;i<n;++i) {
        const VkTimelineSemaphoreSubmitInfo *t=s[i].pNext;
        if (!t || t->sType!=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) continue;
        for (uint32_t j=0;j<t->signalSemaphoreValueCount;++j)
            arm_counter(s[i].pSignalSemaphores[j],t->pSignalSemaphoreValues[j]);
    }
}
static void arm_submits2(const VkSubmitInfo2 *s,uint32_t n) {
    for (uint32_t i=0;i<n;++i) for (uint32_t j=0;j<s[i].signalSemaphoreInfoCount;++j) {
        const VkSemaphoreSubmitInfo *p=s[i].pSignalSemaphoreInfos+j;
        if (p->value) arm_counter(p->semaphore,p->value);
    }
}
static VkResult pump_counter(struct counter *c) {
    uint64_t local;
    pthread_mutex_lock(&c->mutex);
    VkResult r=c->get(c->device,c->semaphore,&local);
    if (!r) {
        uint64_t remote=__atomic_load_n(&c->page->value,__ATOMIC_ACQUIRE);
        while (remote<local && !__atomic_compare_exchange_n(&c->page->value,&remote,local,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {}
        if (remote<local) wake_counter(c);
        if (remote>local) {
            VkSemaphoreSignalInfo signal={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO,
                .semaphore=c->semaphore,.value=remote};
            r=c->signal(c->device,&signal);
        }
    }
    pthread_mutex_unlock(&c->mutex);
    return r;
}
static void pump_device(VkDevice d) {
    for (size_t i=0;i<sizeof(counters)/sizeof(counters[0]);++i)
        if (counters[i].id && counters[i].device==d) (void)pump_counter(&counters[i]);
}
static void *mirror_counter(void *ptr) {
    struct counter *c=ptr;
    unsigned ms=1;
    while (!__atomic_load_n(&c->stop,__ATOMIC_ACQUIRE)) {
        uint32_t epoch=__atomic_load_n(&c->page->epoch,__ATOMIC_ACQUIRE);
        if (pump_counter(c)!=VK_SUCCESS || __atomic_load_n(&c->stop,__ATOMIC_ACQUIRE)) break;
        /* Poll the driver quickly only while a local signal is outstanding.
         * Preserve a slow fallback for work submitted before first export. */
        if (__atomic_load_n(&c->pending,__ATOMIC_ACQUIRE)>__atomic_load_n(&c->page->value,__ATOMIC_ACQUIRE)) ms=1;
        struct timespec pause={.tv_nsec=ms*1000000u};
        long rc=syscall(SYS_futex,&c->page->epoch,FUTEX_WAIT,epoch,&pause,NULL,0);
        if (rc<0 && errno!=ETIMEDOUT && errno!=EINTR && errno!=EAGAIN) nanosleep(&pause,NULL);
        if (ms<32) ms*=2;
    }
    return NULL;
}
static void release_counter(uintptr_t id) {
    struct counter *c=find_counter(id);
    if (!c) return;
    __atomic_store_n(&c->stop,true,__ATOMIC_RELEASE);
    wake_counter(c);
    pthread_join(c->worker,NULL);
    (void)pump_counter(c);
    pthread_mutex_destroy(&c->mutex);
    munmap(c->page,sizeof(*c->page));
    close(c->fd);
    *c=(struct counter){0};
}
static int counter_page(void) {
#ifdef __ANDROID__
    return ASharedMemory_create("uml-vk-counter",sizeof(struct counter_page));
#else
    int fd=memfd_create("uml-vk-counter",MFD_CLOEXEC|MFD_ALLOW_SEALING);
    if (fd>=0 && (ftruncate(fd,sizeof(struct counter_page)) ||
        fcntl(fd,F_ADD_SEALS,F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL))) { close(fd); return -1; }
    return fd;
#endif
}
static VkResult attach_counter(struct counter *c,VkDevice d,struct object *obj,int fd,bool importing) {
    VkSemaphore sem=(VkSemaphore)obj->handle;
    VkResult r=VK_ERROR_OUT_OF_HOST_MEMORY;
    struct counter_page *page=mmap(NULL,sizeof(*page),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if (page==MAP_FAILED) return r;
    if (importing) {
        VkSemaphoreTypeCreateInfo type={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE,.initialValue=__atomic_load_n(&page->value,__ATOMIC_ACQUIRE)};
        VkSemaphoreCreateInfo info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,.pNext=&type};
        r=DRIVER(vkCreateSemaphore)(d,&info,NULL,&sem);
        if (r) { munmap(page,sizeof(*page)); return r; }
    }
    *c=(struct counter){.device=d,.semaphore=sem,.id=obj-table,.fd=fd,.page=page,
        .get=MODERN(vkGetSemaphoreCounterValue),.signal=MODERN(vkSignalSemaphore)};
    r=VK_ERROR_OUT_OF_HOST_MEMORY;
    if (!pthread_mutex_init(&c->mutex,NULL)) {
        if (!pump_counter(c) && !pthread_create(&c->worker,NULL,mirror_counter,c)) {
            if (importing) {
                DRIVER(vkDestroySemaphore)(d,(VkSemaphore)obj->handle,NULL);
                obj->handle=(uintptr_t)sem;
            }
            return VK_SUCCESS;
        }
        pthread_mutex_destroy(&c->mutex);
    }
    if (importing) DRIVER(vkDestroySemaphore)(d,sem,NULL);
    munmap(page,sizeof(*page));
    *c=(struct counter){0};
    return r;
}
static void output_semaphore(VkSemaphore sem,const VkSemaphoreCreateInfo *ci,uint32_t exportable,VkDevice device) {
    uintptr_t id=store((uintptr_t)sem,T_VkSemaphore);
    const VkSemaphoreTypeCreateInfo *type=ci->pNext;
    if (id) {
        table[id].timeline=type && type->sType==VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO &&
            type->semaphoreType==VK_SEMAPHORE_TYPE_TIMELINE;
        table[id].external_sem=exportable;
        table[id].owner=(uintptr_t)device;
    }
    output(&id,8);
}
static VkResult exchange_counter(struct object *dev,struct object *obj,const struct ext_ticket *t,bool exporting) {
    if (!obj->timeline && exporting) return publish_binary(dev,obj,t,SEM_OPAQUE);
    if (!dev->external_sem || !obj->timeline || obj->owner!=dev->handle || (exporting && !obj->external_sem))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    struct lease_metadata expected=lease_meta(dev,sizeof(struct counter_page),0,false);
    expected.type=EXT_COUNTER;
    struct native_lease l={.fd=-1,.meta=expected};
    struct counter *c=find_counter(obj-table);
    if (exporting && c) return lease_exchange(t,&(struct native_lease){.fd=c->fd,.meta=expected},true) ?
        VK_SUCCESS : VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (c) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (!(c=find_counter(0))) return VK_ERROR_TOO_MANY_OBJECTS;
    VkResult r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (exporting) {
        l.fd=counter_page();
        if (l.fd<0) return VK_ERROR_OUT_OF_HOST_MEMORY;
    } else if (!lease_exchange(t,&l,false) || memcmp(&l.meta,&expected,sizeof(expected))) {
        lease_close(&l);
        return r;
    }
    r=attach_counter(c,d,obj,l.fd,!exporting);
    if (r) { lease_close(&l); return r; }
    if (exporting && !lease_exchange(t,&l,true)) {
        release_counter(obj-table);
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    }
    if (!exporting) obj->external_sem=false;
    return VK_SUCCESS;
}
static void external_dispatch(uint32_t op) {
    if (!copy_aware) fail();
    if (op==EXT_BUFFER_CAPS) {
        uint64_t id;
        VkBufferUsageFlags usage;
        input(&id,8); input(&usage,4); check_end();
        VkPhysicalDevice gpu=(VkPhysicalDevice)lookup(id,T_VkPhysicalDevice)->handle;
        VkExternalMemoryProperties p={0};
        if (external_usage(gpu,external_driver(gpu),usage)) {
            p.compatibleHandleTypes=EXT_FD;
            p.externalMemoryFeatures=VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
        }
        output(&p,sizeof(p));
    } else if (op==EXT_ALLOC) {
        struct ext_alloc q;
        input(&q,sizeof(q)); check_end();
        struct object *dev=lookup(q.device,T_VkDevice);
        VkDeviceMemory memory=VK_NULL_HANDLE;
        VkResult r=lease_allocate(dev,&q,&memory);
        output(&r,sizeof(r));
        if (!r) {
            uint64_t id=store((uintptr_t)memory,T_VkDeviceMemory);
            table[id].allocation=q.size;
            table[id].owner=q.device;
            table[id].external=q.importing ? 0 : dev->external;
            table[id].external_index=q.index;
            table[id].external_dedicated=!!q.buffer;
            output(&id,8);
        }
    } else {
        uint64_t device, memory;
        struct ext_ticket ticket;
        input(&device,8); input(&memory,8); input(&ticket,sizeof(ticket)); check_end();
        VkResult r=op==EXT_PUBLISH ? lease_publish(lookup(device,T_VkDevice),device,lookup(memory,T_VkDeviceMemory),&ticket) :
            exchange_counter(lookup(device,T_VkDevice),lookup(memory,T_VkSemaphore),&ticket,op==EXT_SEM_EXPORT);
        output(&r,sizeof(r));
    }
}
