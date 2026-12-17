/* Native binary semaphore test and, separately, a transport-only regression
 * for hosts that have no sync_file Vulkan driver. */
#ifdef UML_SYNC_LEASE_TEST
#include "server.c"
#include <sys/eventfd.h>
#else
#include <vulkan/vulkan.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#endif
#include <sys/wait.h>
#define FAIL(...) do { fprintf(stderr,"sync-test:%d ",__LINE__); fprintf(stderr,__VA_ARGS__); fputc('\n',stderr); return 1; } while(0)
#define CHECK(expr) do { VkResult r_=(expr); if (r_) FAIL("%s returned %d",#expr,r_); } while (0)
static bool ready_fd(int fd,int timeout) {
    struct pollfd p={fd,POLLIN,0};
    return poll(&p,1,timeout)==1 && p.revents==POLLIN;
}
#ifdef UML_SYNC_LEASE_TEST
static int test_lease(bool signaled) {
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
    if (!lease_exchange(&ticket,&l,true)) FAIL("publish");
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
        if (!ready_fd(fd,2000) || (!signaled && !ready_fd(copy.fd,0))) FAIL("lost notification");
        lease_close(&copy);
    }
    lease_close(&l); close(fd);
    int status;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status) || WEXITSTATUS(status)) FAIL("lease exit");
    return 0;
}
int main(void) {
    if (test_lease(false) || test_lease(true)) return 1;
    puts("SYNC_FD lease transport verified with eventfd, delayed readiness, reimport and signaled sentinel");
    return 0;
}
#else
static int pass_fd(int channel, int fd) {
    union { struct cmsghdr h; char bytes[CMSG_SPACE(sizeof(int))]; } control={0};
    uint8_t b=0;
    struct iovec io={&b,1};
    struct msghdr m={.msg_iov=&io,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control.bytes)};
    if (fd>=0) {
        struct cmsghdr *c=CMSG_FIRSTHDR(&m);
        c->cmsg_level=SOL_SOCKET; c->cmsg_type=SCM_RIGHTS; c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&fd,sizeof(fd));
        return sendmsg(channel,&m,MSG_NOSIGNAL)==1 ? 0 : -1;
    }
    if (recvmsg(channel,&m,MSG_CMSG_CLOEXEC)!=1) return -1;
    struct cmsghdr *c=CMSG_FIRSTHDR(&m);
    if (!c || c->cmsg_level!=SOL_SOCKET || c->cmsg_type!=SCM_RIGHTS || c->cmsg_len!=CMSG_LEN(sizeof(int))) return -1;
    memcpy(&fd,CMSG_DATA(c),sizeof(fd));
    return fd;
}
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
        if (fd<0 || !(fcntl(fd,F_GETFD)&FD_CLOEXEC)) FAIL("missing close-on-exec proxy");
        int copy=dup(fd); close(fd);
        if (copy<0 || pass_fd(sock,copy)) FAIL("send proxy");
        close(copy);
        if (opaque) CHECK(vkQueueSubmit(q,1,&signal,fence));
        CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
    } else {
        PFN_vkImportSemaphoreFdKHR import=(PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(d,"vkImportSemaphoreFdKHR");
        if (!import) FAIL("missing importer");
        int fd=pass_fd(sock,-1);
        if (fd<0) FAIL("receive proxy");
        int watch=dup(fd);
        if (watch<0) FAIL("dup proxy");
        VkImportSemaphoreFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
            .semaphore=sem,.handleType=type,.flags=opaque ? 0 : VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,.fd=fd};
        CHECK(import(d,&info));
        if (fcntl(fd,F_GETFD)>=0) FAIL("fd not consumed");
        CHECK(vkQueueSubmit(q,1,&wait,fence));
        CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
        if (!opaque) {
            if (!ready_fd(watch,2000)) FAIL("sync proxy did not signal");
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
