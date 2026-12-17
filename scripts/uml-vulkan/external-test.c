/* Fork before opening the loader. Each process creates its own renderer,
 * exchanges only the opaque fd and completion messages, and uses a private
 * staging allocation for readback. Neither side ever maps the shared memory. */
#include <vulkan/vulkan.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#define FAIL(...) do { fprintf(stderr,"external:%d ",__LINE__); fprintf(stderr,__VA_ARGS__); fputc('\n',stderr); return 1; } while(0)
#define CHECK(expr) do { VkResult r_=(expr); if (r_) FAIL("%s returned %d",#expr,r_); } while (0)
#define OPAQUE VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
#define USE (VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT)
#define A 0x53b0de31u
#define B 0x80ac9f72u
#define BYTES 65536u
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
struct context { VkDevice d; VkSemaphore sem; VkQueue queue; VkCommandPool pool; VkBuffer buf,readback; VkDeviceMemory staging; uint32_t family; };
static void ownership(const struct context *c,VkCommandBuffer cmd,bool acquire) {
    VkBufferMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=acquire ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask=acquire ? VK_ACCESS_TRANSFER_READ_BIT : 0,
        .srcQueueFamilyIndex=acquire ? VK_QUEUE_FAMILY_EXTERNAL : c->family,
        .dstQueueFamilyIndex=acquire ? c->family : VK_QUEUE_FAMILY_EXTERNAL,
        .buffer=c->buf,.size=VK_WHOLE_SIZE};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,1,&b,0,NULL);
}
static int submit(struct context *c,uint32_t expected,uint32_t pattern) {
    VkDevice d=c->d;
    VkCommandBufferAllocateInfo ca={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=c->pool,.commandBufferCount=1,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(d,&ca,&cmd));
    CHECK(vkBeginCommandBuffer(cmd,&(VkCommandBufferBeginInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
    if (expected) {
        ownership(c,cmd,true);
        vkCmdCopyBuffer(cmd,c->buf,c->readback,1,&(VkBufferCopy){.size=BYTES});
        VkMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,1,&barrier,0,NULL,0,NULL);
    }
    if (pattern) {
        vkCmdFillBuffer(cmd,c->buf,0,BYTES,pattern);
        ownership(c,cmd,false);
    }
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo sub={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    uint64_t wait=expected==A ? 1 : 2, signal=pattern==A ? 1 : 2;
    VkTimelineSemaphoreSubmitInfo timeline={.sType=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount=!!expected,.pWaitSemaphoreValues=&wait,
        .signalSemaphoreValueCount=!!pattern,.pSignalSemaphoreValues=&signal};
    if (c->sem) {
        sub.pNext=&timeline;
        sub.waitSemaphoreCount=!!expected;
        sub.pWaitSemaphores=&c->sem;
        sub.pWaitDstStageMask=&stage;
        sub.signalSemaphoreCount=!!pattern;
        sub.pSignalSemaphores=&c->sem;
    }
    VkFence fence;
    CHECK(vkCreateFence(d,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence));
    CHECK(vkQueueSubmit(c->queue,1,&sub,fence));
    CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,10000000000ull));
    vkDestroyFence(d,fence,NULL);
    vkFreeCommandBuffers(d,c->pool,1,&cmd);
    if (expected) {
        uint32_t *words;
        CHECK(vkMapMemory(d,c->staging,0,BYTES,0,(void **)&words));
        for (unsigned i=0;i<BYTES/4;++i) if (words[i]!=expected) FAIL("staging mismatch at word %u",i);
        vkUnmapMemory(d,c->staging);
    }
    return 0;
}
static int run(int sock,bool producer,bool retain) {
    if (retain && !producer) {
        /* The consumer cannot use any payload until the exporting process
         * has destroyed the device and its renderer stream has closed. */
        int status;
        if (wait(&status)<0 || !WIFEXITED(status) || WEXITSTATUS(status)) FAIL("producer failed");
    }
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_MAKE_API_VERSION(0,1,4,0)};
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic,NULL,&instance));
    uint32_t n=1;
    VkPhysicalDevice gpu;
    CHECK(vkEnumeratePhysicalDevices(instance,&n,&gpu));
    if (!n) FAIL("no physical device");
    VkPhysicalDeviceExternalBufferInfo bi={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,.handleType=OPAQUE,.usage=USE};
    VkExternalBufferProperties bp={.sType=VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    vkGetPhysicalDeviceExternalBufferProperties(gpu,&bi,&bp);
    uint32_t features=bp.externalMemoryProperties.externalMemoryFeatures;
    if (features!=(VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) {
        fprintf(stderr,"OPAQUE_FD unavailable, memory features=%u\n",features);
        vkDestroyInstance(instance,NULL); return 77;
    }
    VkQueueFamilyProperties families[32];
    n=32; vkGetPhysicalDeviceQueueFamilyProperties(gpu,&n,families);
    uint32_t family=0;
    while(family<n && !(families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) ++family;
    if (family==n) FAIL("no graphics family");
    float priority=1;
    VkDeviceQueueCreateInfo queue={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,
        .queueCount=1,.pQueuePriorities=&priority};
    bool timeline=getenv("UML_VK_EXTERNAL_SEMAPHORE")!=NULL;
    const char *ext[]={VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME};
    VkPhysicalDeviceTimelineSemaphoreFeatures tf={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
        .timelineSemaphore=VK_TRUE};
    VkSemaphoreTypeCreateInfo type={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE};
    if (timeline) {
        VkPhysicalDeviceExternalSemaphoreInfo si={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
        VkExternalSemaphoreProperties sp={.sType=VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        vkGetPhysicalDeviceExternalSemaphoreProperties(gpu,&si,&sp);
        if (sp.externalSemaphoreFeatures) FAIL("unexpected binary capability");
        si.pNext=&type;
        vkGetPhysicalDeviceExternalSemaphoreProperties(gpu,&si,&sp);
        if (sp.externalSemaphoreFeatures!=(VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT))
            FAIL("missing timeline capability");
    }
    VkDeviceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&queue,
        .enabledExtensionCount=timeline ? 2 : 1,.ppEnabledExtensionNames=ext,.pNext=timeline ? &tf : NULL};
    struct context c={.family=family};
    VkDevice d;
    CHECK(vkCreateDevice(gpu,&ci,NULL,&d)); c.d=d;
    vkGetDeviceQueue(d,family,0,&c.queue);
    PFN_vkGetMemoryFdKHR get=(PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(d,"vkGetMemoryFdKHR");
    if (!get) FAIL("missing vkGetMemoryFdKHR");
    VkExternalMemoryBufferCreateInfo external={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,.handleTypes=OPAQUE};
    VkBufferCreateInfo bc={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.pNext=&external,.size=BYTES,.usage=USE};
    CHECK(vkCreateBuffer(d,&bc,NULL,&c.buf));
    bc.pNext=NULL;
    CHECK(vkCreateBuffer(d,&bc,NULL,&c.readback));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d,c.readback,&req);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(gpu,&mp);
    VkMemoryPropertyFlags flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t idx=0;
    while(idx<mp.memoryTypeCount && (!(req.memoryTypeBits&(1u<<idx)) || (mp.memoryTypes[idx].propertyFlags&flags)!=flags)) ++idx;
    if (idx==mp.memoryTypeCount) FAIL("no coherent staging memory");
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=idx};
    CHECK(vkAllocateMemory(d,&ai,NULL,&c.staging));
    CHECK(vkBindBufferMemory(d,c.readback,c.staging,0));
    VkCommandPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family};
    CHECK(vkCreateCommandPool(d,&pc,NULL,&c.pool));
    vkGetBufferMemoryRequirements(d,c.buf,&req);
    if (!req.memoryTypeBits) FAIL("no external memory type");
    ai.memoryTypeIndex=__builtin_ctz(req.memoryTypeBits); ai.allocationSize=req.size;
    if (timeline) {
        VkExportSemaphoreCreateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .handleTypes=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,.pNext=&type};
        VkSemaphoreCreateInfo sc={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext=producer ? (const void *)&ex : (const void *)&type};
        CHECK(vkCreateSemaphore(d,&sc,NULL,&c.sem));
        if (producer) {
            PFN_vkGetSemaphoreFdKHR export_sem=(PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(d,"vkGetSemaphoreFdKHR");
            if (!export_sem) FAIL("missing export entry point");
            VkSemaphoreGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
                .semaphore=c.sem,.handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
            int fd;
            CHECK(export_sem(d,&info,&fd));
            if (pass_fd(sock,fd)) FAIL("passing semaphore fd failed");
            close(fd);
        } else {
            PFN_vkImportSemaphoreFdKHR import_sem=(PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(d,"vkImportSemaphoreFdKHR");
            if (!import_sem) FAIL("missing import entry point");
            int fd=pass_fd(sock,-1);
            VkImportSemaphoreFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
                .semaphore=c.sem,.handleType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,.fd=fd};
            CHECK(import_sem(d,&info));
            if (fcntl(fd,F_GETFD)>=0) FAIL("semaphore fd not consumed");
        }
    }
    VkDeviceMemory memory;
    if (producer) {
        VkExportMemoryAllocateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,.handleTypes=OPAQUE};
        ai.pNext=&ex;
        CHECK(vkAllocateMemory(d,&ai,NULL,&memory));
        CHECK(vkBindBufferMemory(d,c.buf,memory,0));
        if ((!timeline || retain) && submit(&c,0,A)) FAIL("initial fill failed");
        VkMemoryGetFdInfoKHR gi={.sType=VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,.memory=memory,.handleType=OPAQUE};
        int fd=-1;
        CHECK(get(d,&gi,&fd));
        if (!(fcntl(fd,F_GETFD)&FD_CLOEXEC)) FAIL("missing close-on-exec");
        int second=dup(fd); close(fd);
        if (second<0 || pass_fd(sock,second)) FAIL("passing fd failed");
        close(second);
        if (!retain) {
            char ok;
            if (recv(sock,&ok,1,0)!=1 || ok!=1) FAIL("consumer did not finish");
            if (timeline) {
                usleep(50000);
                if (submit(&c,0,A)) FAIL("delayed fill failed");
            }
            if (submit(&c,B,0)) FAIL("return data failed");
        }
    } else {
        int fd=pass_fd(sock,-1);
        if (fd<0) FAIL("invalid producer handle");
        VkImportMemoryFdInfoKHR im={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,.handleType=OPAQUE,.fd=fd};
        ai.pNext=&im;
        ai.allocationSize+=4096;
        if (vkAllocateMemory(d,&ai,NULL,&memory)!=VK_ERROR_INVALID_EXTERNAL_HANDLE || fcntl(fd,F_GETFD)<0)
            FAIL("wrong size accepted or descriptor consumed");
        ai.allocationSize=req.size;
        CHECK(vkAllocateMemory(d,&ai,NULL,&memory));
        if (fcntl(fd,F_GETFD)>=0) FAIL("descriptor not consumed");
        CHECK(vkBindBufferMemory(d,c.buf,memory,0));
        if (!retain && timeline && send(sock,"\1",1,MSG_NOSIGNAL)!=1) FAIL("consumer arm failed");
        if (submit(&c,A,B)) FAIL("consumer data failed");
        if (!retain && !timeline && send(sock,"\1",1,MSG_NOSIGNAL)!=1) FAIL("consumer ack failed");
    }
    if (timeline) {
        uint64_t value=0;
        CHECK(vkGetSemaphoreCounterValue(d,c.sem,&value));
        if (value!=(retain && producer ? 1u : 2u)) FAIL("unexpected counter value");
        vkDestroySemaphore(d,c.sem,NULL);
    }
    vkDestroyCommandPool(d,c.pool,NULL);
    vkDestroyBuffer(d,c.buf,NULL); vkDestroyBuffer(d,c.readback,NULL);
    vkFreeMemory(d,memory,NULL); vkFreeMemory(d,c.staging,NULL);
    vkDestroyDevice(d,NULL); vkDestroyInstance(instance,NULL);
    return 0;
}
int main(void) {
    int pair[2];
    if (socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair)) return 2;
    pid_t child=fork();
    if (child<0) return 3;
    close(pair[!child]);
    bool retain=getenv("UML_VK_EXTERNAL_RETAIN")!=NULL;
    int r=run(pair[!!child],retain ? child==0 : child!=0,retain);
    close(pair[!!child]);
    if (!child) return r;
    if (retain) {
        if (!r) puts("OPAQUE_FD: retained after exporter teardown and exit, 16384 words verified");
        return r;
    }
    int status;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status)) return 4;
    if (r || WEXITSTATUS(status)) return r ? r : WEXITSTATUS(status);
    if (getenv("UML_VK_EXTERNAL_SEMAPHORE")) puts("GPU timeline external wait-before-signal and return signal verified, value=2");
    puts("OPAQUE_FD: two independent Vulkan processes, 16384 words each way, ownership and fence verified");
    return 0;
}
