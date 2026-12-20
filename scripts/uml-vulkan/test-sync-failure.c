/* Build the real guest and renderer in separate translation units. Only the
 * Vulkan driver and the ACK from the local lease are test doubles. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <stdbool.h>
#include <unistd.h>
enum fault { PREPARE, DRIVER_ERROR, NO_ACK, NO_ACK_SENTINEL };
int test_sync_client(int fd,enum fault mode,bool is_fence);
void test_mapping_filter(void);

#ifdef UML_ICD_TEST
#include "client.c"
void test_mapping_filter(void) {
    /* No stream is open. Any redundant RPC here fails the test. */
    VkDevice device=(VkDevice)&handles[1];
    uint8_t data=1, last=0;
    struct mapping m={.r={.device=1,.memory=3,.size=1},.data=&data,.last=&last};
    maps=&m;
    noncoherent[1]=1u<<2;
    track_allocation(device,(VkDeviceMemory)3,2,false);
    sync_mappings(device,true);
    sync_mappings(device,false);
    assert(last==0);
    /* A plain transfer destination can be downloaded after a wait. It
     * must never trigger an implicit upload on a noncoherent heap. */
    access_map[5].readback=true;
    track_binding(3,5);
    assert(access_map[3].readback && access_map[3].explicit_sync);
    sync_mappings(device,true);
    assert(last==0);
    track_binding(3,5); /* Even a second transfer destination is an alias. */
    assert(!access_map[3].readback);
    sync_mappings(device,false);
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    stream=pair[0];
    use_delta=true;
    maps=NULL;
    const uint32_t value=0x57ca125f;
    const uint32_t responses[]={
        16,VK_SUCCESS,0,sizeof(value),0,
        0,0,
        16,VK_SUCCESS,0,sizeof(value),0,
        12,0,0,value,
        0
    };
    assert(write(pair[1],responses,sizeof(responses))==sizeof(responses));
    void *ptr=NULL;
    VkDeviceMemory memory=(VkDeviceMemory)3;
    assert(wrap_vkMapMemory(device,memory,0,sizeof(value),0,&ptr)==VK_SUCCESS);
    assert(!maps->last);
    memcpy(ptr,&value,sizeof(value));
    sync_explicit(maps,0,sizeof(value),true);
    assert(access_map[3].flushed);
    wrap_vkUnmapMemory(device,memory);
    assert(wrap_vkMapMemory(device,memory,0,sizeof(value),0,&ptr)==VK_SUCCESS);
    assert(maps->last && !memcmp(ptr,&value,sizeof(value)));
    wrap_vkUnmapMemory(device,memory);
    assert(!maps && buffered.pos==buffered.end);
    close(pair[0]);
    close(pair[1]);
    stream=-1;
    use_delta=false;
    maps=&m;
    track_allocation(device,(VkDeviceMemory)3,2,true);
    assert(!access_map[3].flushed);
    track_binding(3,5);
    sync_mappings(device,false); /* Device-address allocations stay explicit. */
    access_map[5]=(struct access_info){0};
    track_allocation(device,(VkDeviceMemory)3,0,false);
    access_map[4].source_only=true;
    track_binding(3,4);
    sync_mappings(device,false);
    track_binding(3,5); /* writable alias, then another read-only bind */
    track_binding(3,4);
    assert(access_map[3].may_write && !access_map[3].explicit_sync);
    track_allocation(device,(VkDeviceMemory)3,0,true);
    assert(!access_map[3].bound && !access_map[3].tracked);
    maps=NULL;
    noncoherent[1]=0;
    access_map[3]=access_map[4]=(struct access_info){0};
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    const uint32_t retries[]={
        4,VK_ERROR_OUT_OF_HOST_MEMORY,
        4,VK_SUCCESS,
        4,VK_ERROR_OUT_OF_DEVICE_MEMORY
    };
    assert(write(pair[1],retries,sizeof(retries))==sizeof(retries));
    assert(!shutdown(pair[1],SHUT_WR));
    stream=pair[0];
    maps=&m;
    VkQueue queue=(VkQueue)&handles[2];
    tail_fences[2]=(VkFence)3;
    tail_pending[2]=true;
    assert(wait_tail(device,queue)==VK_ERROR_OUT_OF_HOST_MEMORY);
    assert(tail_pending[2] && !internal_tail);
    assert(wait_tail(device,queue)==VK_ERROR_OUT_OF_DEVICE_MEMORY);
    assert(!tail_pending[2] && !internal_tail && buffered.pos==buffered.end);
    tail_fences[2]=VK_NULL_HANDLE;
    maps=NULL;
    close(pair[0]);
    close(pair[1]);
    stream=-1;
}
int test_sync_client(int fd,enum fault mode,bool is_fence) {
    lost=false; /* A new renderer for each independent case. */
    stream=fd;
    interop_api=true;
    external_devices[1]=UML_EXT_FENCE|UML_EXT_SEMAPHORE;
    VkDevice d=(VkDevice)&handles[1];
    VkFence f=(VkFence)2;
    int out=-42;
    VkResult r=is_fence ? wrap_vkGetFenceFdKHR(d,&(VkFenceGetFdInfoKHR){
        .sType=VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,.fence=f,.handleType=FENCE_SYNC},&out) :
        wrap_vkGetSemaphoreFdKHR(d,&(VkSemaphoreGetFdInfoKHR){
        .sType=VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,.semaphore=(VkSemaphore)2,.handleType=SEM_SYNC},&out);
    assert(out==-42 && publishing==-1 && incoming.pos==incoming.len && !outgoing.len);
    if (mode==PREPARE || mode==DRIVER_ERROR) {
        assert(r==(mode==PREPARE ? VK_ERROR_TOO_MANY_OBJECTS : VK_ERROR_OUT_OF_HOST_MEMORY));
        assert(!lost && stream==fd && wrap_vkDeviceWaitIdle(d)==VK_SUCCESS);
        close(fd);
        stream=-1;
    } else {
        assert(r==VK_ERROR_DEVICE_LOST && lost && stream<0);
        assert(wrap_vkWaitForFences(d,1,&f,VK_TRUE,UINT64_MAX)==VK_ERROR_DEVICE_LOST);
        assert(wrap_vkWaitSemaphores(d,NULL,UINT64_MAX)==VK_ERROR_DEVICE_LOST);
        assert(wrap_vkDeviceWaitIdle(d)==VK_ERROR_DEVICE_LOST);
    }
    return 0;
}
#else
#include "server.c"
#include <sys/eventfd.h>
#include <sys/wait.h>
static enum fault fault;
static bool fence;
static int calls;
static VkResult driver_get(int *fd) {
    assert(fault!=PREPARE && !eventfd_write(calls,1));
    if (fault==DRIVER_ERROR) return VK_ERROR_OUT_OF_HOST_MEMORY;
    *fd=fault==NO_ACK_SENTINEL ? -1 : eventfd(1,EFD_CLOEXEC);
    assert(fault==NO_ACK_SENTINEL || *fd>=0);
    return VK_SUCCESS;
}
static VkResult get_fence(VkDevice d,const VkFenceGetFdInfoKHR *q,int *fd) {
    assert(fence && d==(VkDevice)1 && q->fence==(VkFence)2 && q->handleType==FENCE_SYNC);
    return driver_get(fd);
}
static VkResult get_semaphore(VkDevice d,const VkSemaphoreGetFdInfoKHR *q,int *fd) {
    assert(!fence && d==(VkDevice)1 && q->semaphore==(VkSemaphore)2 && q->handleType==SEM_SYNC);
    return driver_get(fd);
}
static VkResult idle(VkDevice d);
static PFN_vkVoidFunction device_proc(VkDevice d,const char *name) {
    assert(d==(VkDevice)1);
    if (!strcmp(name,"vkGetFenceFdKHR")) return (PFN_vkVoidFunction)get_fence;
    if (!strcmp(name,"vkGetSemaphoreFdKHR")) return (PFN_vkVoidFunction)get_semaphore;
    if (!strcmp(name,"vkDeviceWaitIdle")) return (PFN_vkVoidFunction)idle;
    return NULL;
}
static void properties(VkPhysicalDevice gpu,VkPhysicalDeviceProperties2 *p) {
    assert(!gpu && p->pNext);
}
static VkResult idle(VkDevice d) {
    assert(d==(VkDevice)1 && (fault==PREPARE || fault==DRIVER_ERROR));
    return VK_SUCCESS;
}
static PFN_vkVoidFunction resolver(VkInstance instance,const char *name) {
    assert(!instance);
    if (!strcmp(name,"vkGetPhysicalDeviceProperties2")) return (PFN_vkVoidFunction)properties;
    if (!strcmp(name,"vkDeviceWaitIdle")) return (PFN_vkVoidFunction)idle;
    assert(!strcmp(name,"vkGetDeviceProcAddr"));
    return (PFN_vkVoidFunction)device_proc;
}
static void lease(int listener) {
    int guest=accept(listener,NULL,NULL);
    uint32_t hello[4],expected[]={UML_ICD_VERSION,UML_TURNIP_MAGIC,EXT_LEASE,0};
    assert(lease_bytes(guest,hello,sizeof(hello),false) && !memcmp(hello,expected,sizeof(hello)));
    struct ext_ticket t={.magic=EXT_LEASE,.driver=UML_TURNIP_MAGIC};
    assert(getrandom(t.key,sizeof(t.key),0)==sizeof(t.key));
    int local=lease_socket(&t,true);
    assert(local>=0 && lease_bytes(guest,&t,sizeof(t),true));
    int s=accept(local,NULL,NULL);
    struct lease_request request;
    assert(lease_bytes(s,&request,sizeof(request),false) && !memcmp(&t,&request.ticket,sizeof(t)));
    assert(request.publish==LEASE_RESERVE_SYNC);
    uint8_t ready=fault!=PREPARE;
    assert(lease_bytes(s,&ready,1,true));
    if (fault==NO_ACK || fault==NO_ACK_SENTINEL) {
        struct native_lease l={.fd=-1};
        assert(lease_io(s,&l,false));
        if (fault==NO_ACK) {
            eventfd_t value;
            assert(l.meta.type==EXT_SYNC && !eventfd_read(l.fd,&value) && value==1);
        } else assert(l.meta.type==EXT_SIGNALED && l.fd==-1);
        lease_close(&l);
    } else assert(recv(s,&ready,1,0)==0);
    close(s); /* Simulate the lease exiting before its commit ACK. */
    assert(recv(guest,&ready,1,0)==0); /* guest discarded the provisional fd */
    _exit(0);
}
static void test(int listener) {
    calls=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
    assert(calls>=0);
    pid_t worker=fork();
    assert(worker>=0);
    if (!worker) { alarm(5); lease(listener); }
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair));
    pid_t renderer=fork();
    assert(renderer>=0);
    if (!renderer) {
        alarm(5);
        close(pair[0]);
        interop_api=true;
        turnip=resolver;
        table[1]=(struct object){.handle=1,.type=T_VkDevice,.native_fence=FENCE_SYNC,.native_sem=SEM_SYNC};
        table[2]=(struct object){.handle=2,.owner=1,.type=fence ? T_VkFence : T_VkSemaphore,
            .native_fence=FENCE_SYNC,.external_sem=SEM_SYNC};
        init_dispatch(&table[1]);
        next=3;
        uml_icd_serve(pair[1],UML_ICD_MAGIC);
        abort();
    }
    close(pair[1]);
    /* A duplicate keeps the client endpoint alive. A legacy client may not
     * recognize lost as fatal, so the renderer itself must terminate. */
    int watch=fault>=NO_ACK ? dup(pair[0]) : -1;
    alarm(5);
    assert(!test_sync_client(pair[0],fault,fence));
    if (fault>=NO_ACK) {
        uint8_t byte;
        assert(watch>=0 && recv(watch,&byte,1,0)==0);
        close(watch);
    }
    int status;
    assert(waitpid(worker,&status,0)==worker && status==0);
    assert(waitpid(renderer,&status,0)==renderer && status==0);
    alarm(0);
    eventfd_t count;
    if (fault==PREPARE) assert(eventfd_read(calls,&count)<0 && errno==EAGAIN);
    else assert(!eventfd_read(calls,&count) && count==1);
    close(calls);
}
int main(void) {
    test_mapping_filter();
    setenv("UML_VK_DRIVER","turnip",1);
    unsetenv("UML_SYNC_REQUIRE_NATIVE");
    struct sockaddr_un addr={.sun_family=AF_UNIX};
    snprintf(addr.sun_path,sizeof(addr.sun_path),"./lease-%d.sock",getpid());
    setenv("UML_TEST_SOCKET",addr.sun_path,1);
    int listener=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    assert(listener>=0 && !bind(listener,(void *)&addr,sizeof(addr)) && !listen(listener,2));
    for (unsigned i=0;i<2;i++) {
        fence=i;
        for (fault=PREPARE;fault<=NO_ACK_SENTINEL;++fault) test(listener);
    }
    close(listener);
    assert(!unlink(addr.sun_path));
    puts("SYNC_FD publication failure verified for fence and semaphore, preflight, driver error, lost ACK and sentinel");
    return 0;
}
#endif
