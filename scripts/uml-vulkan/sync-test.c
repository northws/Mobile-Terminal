/* Native binary semaphore test and, separately, a transport-only regression
 * for hosts that have no sync_file Vulkan driver. */
#ifdef UML_SYNC_LEASE_TEST
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <sys/ioctl.h>
#include <linux/sync_file.h>
/* eventfd supplies poll readiness. Model the sync_file-only status ioctl
 * inside this test translation unit, including an interrupted first call. */
static int driver_status;
static int status_query(int fd,unsigned long cmd,struct sync_file_info *info) {
    static int attempts;
    if (fd<0 || cmd!=SYNC_IOC_FILE_INFO || !driver_status) { errno=ENOTTY; return -1; }
    if (!attempts++) { errno=EINTR; return -1; }
    info->status=driver_status;
    return 0;
}
#define ioctl status_query
#include "server.c"
#undef ioctl
#include <sys/eventfd.h>
#endif
#include "sync-test-common.h"
#ifdef UML_SYNC_LEASE_TEST
static int test_lease(bool signaled,int completion) {
    driver_status=completion;
    int pair[2];
    if (socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair)) FAIL("socketpair");
    pid_t child=fork();
    if (child<0) FAIL("fork");
    if (!child) {
        close(pair[0]); stream=pair[1]; external_lease(UML_ICD_MAGIC); _exit(0);
    }
    close(pair[1]);
    int fd=pair[0];
    struct ext_ticket ticket;
    if (recv(fd,&ticket,sizeof(ticket),MSG_WAITALL)!=sizeof(ticket)) FAIL("lease ticket");
    struct native_lease l={.meta.type=signaled ? EXT_SIGNALED : EXT_SYNC,.fd=-1};
    if (!signaled && (l.fd=eventfd(0,EFD_CLOEXEC))<0) FAIL("eventfd");
    int reservation=lease_begin(&ticket,LEASE_RESERVE_SYNC);
    if (reservation<0 || commit_sync_export(reservation,&l) || sync_export_lost) FAIL("publish");
    for (int pass=0;pass<2;++pass) {
        sync_prepare();
        if (sync_listener<0) FAIL("prepare");
        /* Partial writes model fragmentation by the UML transport. */
        const char *p=(void *)&sync_challenge;
        if (send(fd,p,1,MSG_NOSIGNAL)!=1 || send(fd,p+1,sizeof(sync_challenge)-1,MSG_NOSIGNAL)!=sizeof(sync_challenge)-1)
            FAIL("challenge");
        struct native_lease copy={.fd=-1};
        if (!sync_receive(&sync_challenge,&copy) || copy.meta.type!=l.meta.type || (copy.fd==-1)!=signaled) FAIL("callback");
        sync_cancel();
        if (!signaled && !pass) {
            if (ready_fd(fd,20) || ready_fd(copy.fd,0)) FAIL("early readiness");
            if (eventfd_write(l.fd,1)) FAIL("signal");
        }
        if (completion<=0) {
            struct pollfd pfd={fd,POLLIN,0};
            char byte;
            if (poll(&pfd,1,2000)!=1 || recv(fd,&byte,1,MSG_DONTWAIT)!=0) FAIL("bad sync_file reported success");
            lease_close(&copy);
            break;
        }
        if (!ready_fd(fd,2000) || (!signaled && !ready_fd(copy.fd,0))) FAIL("lost notification");
        lease_close(&copy);
    }
    lease_close(&l); close(fd);
    int status;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status) || WEXITSTATUS(status)) FAIL("lease exit");
    return 0;
}
/* The retirement queue is host-only. Exercise its limit with eventfds and
 * verify native destruction through a test-only dispatch resolver. */
static VkDevice target_device;
static unsigned destructions;
static void destroy_retired(VkDevice d,VkFence f,const VkAllocationCallbacks *allocator) {
    if (d!=target_device || !f || allocator) abort();
    ++destructions;
}
static PFN_vkVoidFunction test_resolver(VkInstance instance,const char *name) {
    if (instance || strcmp(name,"vkDestroyFence")) abort();
    return (PFN_vkVoidFunction)destroy_retired;
}
static int test_retirement(void) {
    VkDevice a=(VkDevice)1,b=(VkDevice)2;
    struct object dev={.native_fence=FENCE_SYNC},obj={.temporary_fence=true};
    if (replace_exported_fence(&dev,&obj)) FAIL("temporary import lost");
    dev.native_fence=FENCE_HANDLES;
    obj.temporary_fence=false;
    if (replace_exported_fence(&dev,&obj)) FAIL("opaque payload lost");
    dev.native_fence=FENCE_SYNC;
    turnip=test_resolver;
    if (collect_exported_fences(VK_NULL_HANDLE,true)) FAIL("null device cleanup");
    if (replace_exported_fence(&dev,&obj)) FAIL("Turnip override");
    for (unsigned i=0;i<32;++i) {
        VkDevice d=i&1 ? b : a;
        struct exported_fence *slot=collect_exported_fences(d,false);
        if (!slot) FAIL("early limit");
        *slot=(struct exported_fence){d,(VkFence)(uintptr_t)(i+1),eventfd(0,EFD_CLOEXEC)};
        if (slot->fd<0) FAIL("eventfd");
    }
    if (collect_exported_fences(a,false) || collect_exported_fences(b,false) || destructions) FAIL("pending object freed");
    int fd=retired[0].fd;
    target_device=retired[0].device;
    VkDevice other=target_device==a ? b : a;
    if (eventfd_write(fd,1) || collect_exported_fences(other,false)) FAIL("device isolation");
    if (!collect_exported_fences(target_device,false) || destructions!=1 || fcntl(fd,F_GETFD)>=0 || errno!=EBADF)
        FAIL("completed fence not reclaimed");
    collect_exported_fences(target_device,true);
    if (destructions!=16) FAIL("device cleanup");
    target_device=other;
    collect_exported_fences(other,true);
    if (destructions!=32) FAIL("device leak");
    turnip=NULL;
    return 0;
}
int main(void) {
    if (test_retirement()) return 1;
    puts("Fence retirement verified, bounded pressure, device isolation, completion and teardown");
    if (test_lease(false,1) || test_lease(true,1) || test_lease(false,-EIO) || test_lease(false,0)) return 1;
    puts("SYNC_FD lease transport verified with eventfd, delayed readiness, reimport, signaled sentinel and driver errors");
    return 0;
}
#else
static int run(int sock,bool producer,bool opaque) {
    VkExternalSemaphoreHandleTypeFlagBits type=opaque ? VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT :
        VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_MAKE_API_VERSION(0,1,4,0)};
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic,NULL,&instance));
    uint32_t n=1;
    VkPhysicalDevice gpu;
    CHECK(vkEnumeratePhysicalDevices(instance,&n,&gpu));
    if (!n) FAIL("no physical device");
    VkPhysicalDeviceExternalSemaphoreInfo si={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,.handleType=type};
    VkExternalSemaphoreProperties sp={.sType=VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    vkGetPhysicalDeviceExternalSemaphoreProperties(gpu,&si,&sp);
    if (!sp.externalSemaphoreFeatures) {
        if (producer) printf("SKIP binary %s not supported by this driver\n",opaque ? "OPAQUE_FD" : "SYNC_FD");
        vkDestroyInstance(instance,NULL); return 77;
    }
    if (sp.externalSemaphoreFeatures!=(VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)
        || !(sp.compatibleHandleTypes&type)) FAIL("inconsistent binary capability");
    VkQueueFamilyProperties families[32];
    n=32; vkGetPhysicalDeviceQueueFamilyProperties(gpu,&n,families);
    uint32_t family=0;
    while(family<n && !(families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) ++family;
    if (family==n) FAIL("no graphics family");
    float priority=1;
    VkDeviceQueueCreateInfo queue={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,
        .queueCount=1,.pQueuePriorities=&priority};
    const char *ext=VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&queue,
        .enabledExtensionCount=1,.ppEnabledExtensionNames=&ext};
    VkDevice d;
    CHECK(vkCreateDevice(gpu,&dc,NULL,&d));
    VkQueue q;
    vkGetDeviceQueue(d,family,0,&q);
    VkSemaphore sem;
    VkExportSemaphoreCreateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,.handleTypes=type};
    VkSemaphoreCreateInfo sc={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,.pNext=producer ? &ex : NULL};
    CHECK(vkCreateSemaphore(d,&sc,NULL,&sem));
    VkFence fence;
    CHECK(vkCreateFence(d,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence));
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo signal={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.signalSemaphoreCount=1,.pSignalSemaphores=&sem};
    VkSubmitInfo wait={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.waitSemaphoreCount=1,.pWaitSemaphores=&sem,.pWaitDstStageMask=&stage};
    if (producer) {
        PFN_vkGetSemaphoreFdKHR get=(PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(d,"vkGetSemaphoreFdKHR");
        if (!get) FAIL("missing exporter");
        VkSemaphoreGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,.semaphore=sem,.handleType=type};
        int fd=-1;
        if (!opaque) CHECK(vkQueueSubmit(q,1,&signal,fence));
        CHECK(get(d,&info,&fd));
        if (fd<0 || !(fcntl(fd,F_GETFD)&FD_CLOEXEC)) FAIL("missing close-on-exec fd");
        int copy=dup(fd); close(fd);
        if (copy<0 || pass_fd(sock,copy)) FAIL("send fd");
        close(copy);
        if (opaque) CHECK(vkQueueSubmit(q,1,&signal,fence));
        CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
    } else {
        PFN_vkImportSemaphoreFdKHR import=(PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(d,"vkImportSemaphoreFdKHR");
        if (!import) FAIL("missing importer");
        int fd=pass_fd(sock,-1);
        if (fd<0) FAIL("receive fd");
        int watch=dup(fd);
        if (watch<0) FAIL("dup fd");
        VkImportSemaphoreFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
            .semaphore=sem,.handleType=type,.flags=opaque ? 0 : VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,.fd=fd};
        CHECK(import(d,&info));
        if (fcntl(fd,F_GETFD)>=0) FAIL("fd not consumed");
        CHECK(vkQueueSubmit(q,1,&wait,fence));
        CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
        if (!opaque) {
            if (!verify_sync_file(watch)) FAIL("guest SYNC_FD verification failed");
            CHECK(vkResetFences(d,1,&fence));
            info.fd=-1;
            CHECK(import(d,&info));
            CHECK(vkQueueSubmit(q,1,&wait,fence));
            CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
        }
        close(watch);
    }
    vkDestroyFence(d,fence,NULL);
    vkDestroySemaphore(d,sem,NULL);
    vkDestroyDevice(d,NULL);
    vkDestroyInstance(instance,NULL);
    return 0;
}
int main(void) {
    int pair[2];
    if (socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair)) FAIL("socketpair");
    bool opaque=getenv("UML_VK_SYNC_OPAQUE")!=NULL;
    pid_t child=fork();
    if (child<0) FAIL("fork");
    close(pair[!child]);
    int result=run(pair[!!child],child!=0,opaque);
    close(pair[!!child]);
    if (!child) return result;
    int status;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status) || WEXITSTATUS(status)!=result) FAIL("consumer failed");
    if (!result) puts(opaque ? "Binary OPAQUE_FD across Vulkan processes verified, GPU signal after export and fence wait" :
        "Binary SYNC_FD across Vulkan processes verified, temporary import, poll, GPU fence wait and -1");
    return result;
}
#endif
