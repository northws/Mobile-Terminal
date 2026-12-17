/* The exporter and importer use independent Vulkan instances and devices. */
#include "sync-test-common.h"
static int run(int sock,bool producer,bool opaque) {
    VkExternalFenceHandleTypeFlagBits type=opaque ? VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT :
        VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT;
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_MAKE_API_VERSION(0,1,4,0)};
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic,NULL,&instance));
    uint32_t n=1;
    VkPhysicalDevice gpu;
    CHECK(vkEnumeratePhysicalDevices(instance,&n,&gpu));
    if (!n) FAIL("no physical device");
    VkPhysicalDeviceExternalFenceInfo si={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,.handleType=type};
    VkExternalFenceProperties sp={.sType=VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES};
    vkGetPhysicalDeviceExternalFenceProperties(gpu,&si,&sp);
    if (!sp.externalFenceFeatures) {
        if (producer) printf("SKIP fence %s not supported by this driver\n",opaque ? "OPAQUE_FD" : "SYNC_FD");
        vkDestroyInstance(instance,NULL); return 77;
    }
    if (sp.externalFenceFeatures!=(VK_EXTERNAL_FENCE_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT)
        || !(sp.compatibleHandleTypes&type)) FAIL("inconsistent fence capability");
    VkQueueFamilyProperties families[32];
    n=32; vkGetPhysicalDeviceQueueFamilyProperties(gpu,&n,families);
    uint32_t family=0;
    while(family<n && !(families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) ++family;
    if (family==n) FAIL("no graphics family");
    float priority=1;
    VkDeviceQueueCreateInfo queue={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,
        .queueCount=1,.pQueuePriorities=&priority};
    const char *ext=VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME;
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&queue,
        .enabledExtensionCount=1,.ppEnabledExtensionNames=&ext};
    VkDevice d;
    CHECK(vkCreateDevice(gpu,&dc,NULL,&d));
    VkQueue q;
    vkGetDeviceQueue(d,family,0,&q);
    VkExportFenceCreateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,.handleTypes=type};
    VkFenceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,.pNext=producer ? &ex : NULL};
    VkFence fence;
    CHECK(vkCreateFence(d,&ci,NULL,&fence));
    if (producer) {
        PFN_vkGetFenceFdKHR get=(PFN_vkGetFenceFdKHR)vkGetDeviceProcAddr(d,"vkGetFenceFdKHR");
        if (!get) FAIL("missing exporter");
        VkFenceGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,.fence=fence,.handleType=type};
        int fd=-1;
        if (!opaque) CHECK(vkQueueSubmit(q,0,NULL,fence));
        CHECK(get(d,&info,&fd));
        if (fd<0 || !(fcntl(fd,F_GETFD)&FD_CLOEXEC)) FAIL("missing close-on-exec fd");
        int copy=dup(fd); close(fd);
        if (copy<0 || pass_fd(sock,copy)) FAIL("send fd");
        close(copy);
        if (opaque) CHECK(vkQueueSubmit(q,0,NULL,fence));
        CHECK(vkQueueWaitIdle(q));
        if (!opaque) {
            VkResult after=vkGetFenceStatus(d,fence);
            if (after!=VK_NOT_READY) FAIL("SYNC_FD export did not reset fence, status=%d",after);
            /* Reuse the same guest handle without an explicit reset, as
             * required by copy transference. The importer owns the old work. */
            CHECK(vkQueueSubmit(q,0,NULL,fence));
            CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
            CHECK(vkGetFenceStatus(d,fence));
        }
    } else {
        PFN_vkImportFenceFdKHR import=(PFN_vkImportFenceFdKHR)vkGetDeviceProcAddr(d,"vkImportFenceFdKHR");
        if (!import) FAIL("missing importer");
        int fd=pass_fd(sock,-1);
        if (fd<0) FAIL("receive fd");
        int watch=dup(fd);
        if (watch<0) FAIL("dup fd");
        VkImportFenceFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_FENCE_FD_INFO_KHR,
            .fence=fence,.handleType=type,.flags=opaque ? 0 : VK_FENCE_IMPORT_TEMPORARY_BIT,.fd=fd};
        CHECK(import(d,&info));
        if (fcntl(fd,F_GETFD)>=0) FAIL("fd not consumed");
        CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
        CHECK(vkGetFenceStatus(d,fence));
        if (!opaque) {
            if (!verify_sync_file(watch)) FAIL("guest SYNC_FD verification failed");
            CHECK(vkResetFences(d,1,&fence));
            if (vkGetFenceStatus(d,fence)!=VK_NOT_READY) FAIL("temporary import not released");
            info.fd=-1;
            CHECK(import(d,&info));
            CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
            CHECK(vkResetFences(d,1,&fence));
            CHECK(vkQueueSubmit(q,0,NULL,fence));
            CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
        }
        close(watch);
    }
    vkDestroyFence(d,fence,NULL);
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
    if (!result) puts(opaque ? "External VkFence OPAQUE_FD verified across processes after export" :
        "External VkFence SYNC_FD verified across processes, import, wait, reset, producer reuse, poll and -1");
    return result;
}
