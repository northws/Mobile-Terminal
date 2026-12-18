/* Two processes, two devices, one dedicated optimal image. The socket carries
 * external handles, allocation metadata and acknowledgements only. Neither
 * process maps the image. Run image-test [rgba|bgra|nv12|i420|p010 [width height]], optionally
 * with UML_VK_EXTERNAL_SEMAPHORE=1 for a shared timeline or
 * UML_VK_IMAGE_SYNC_FD=1 for two one-shot binary sync files in place of the ACK.
 * UML_VK_IMAGE_RETRY=1 adds an invalid import probe specific to the UML ICD.
 * UML_VK_IMAGE_COPY2=1 exercises the Vulkan 1.3 image-to-buffer command. */
#include <vulkan/vulkan.h>
#include "../uml-prime.h"
/* Optional test-uml-va input on inherited fd 3. Use a different pattern
 * for the return trip, so a missing ownership transfer cannot pass. */
static uint8_t *reference;
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FAIL(...) do { fprintf(stderr,"image:%d ",__LINE__); fprintf(stderr,__VA_ARGS__); fputc('\n',stderr); return 1; } while (0)
#define CHECK(expr) do { VkResult r_=(expr); if (r_) FAIL("%s returned %d",#expr,r_); } while (0)
#define OPAQUE VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
#define SEM_FD VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT
#define SYNC_FD VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT
#define USAGE (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)
#define PAD 0xa5
#define NV12 VK_FORMAT_G8_B8R8_2PLANE_420_UNORM
#define I420 VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM
#define P010 VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16
static unsigned planes(VkFormat f) { return f==I420 ? 3 : f==NV12 || f==P010 ? 2 : 1; }

struct context {
    VkDevice device;
    VkQueue queue;
    VkCommandPool pool;
    VkSemaphore timeline, inbound, outbound;
    int sock;
    VkImage image;
    VkBuffer staging;
    VkDeviceMemory host;
    VkExtent3D extent;
    VkFormat format;
    uint32_t family, texel_bytes[3];
    VkBufferImageCopy regions[3];
    VkDeviceSize frame;
};

/* OPAQUE_FD import requires the exporter's allocation size and memory type.
 * vkGetMemoryFdPropertiesKHR cannot be used with this handle type. */
struct allocation { VkDeviceSize size; uint32_t type; };
static int pass_fd(int sock,int fd,struct allocation *a) {
    union { struct cmsghdr header; char bytes[CMSG_SPACE(sizeof(int))]; } control={0};
    struct iovec iov={a,sizeof(*a)};
    struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,.msg_controllen=sizeof(control.bytes)};
    if (fd>=0) {
        struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
        h->cmsg_level=SOL_SOCKET; h->cmsg_type=SCM_RIGHTS; h->cmsg_len=CMSG_LEN(sizeof(fd));
        memcpy(CMSG_DATA(h),&fd,sizeof(fd));
        return sendmsg(sock,&msg,MSG_NOSIGNAL)==sizeof(*a) ? 0 : -1;
    }
    if (recvmsg(sock,&msg,MSG_CMSG_CLOEXEC)!=sizeof(*a) || (msg.msg_flags&(MSG_CTRUNC|MSG_TRUNC))) return -1;
    struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
    if (!h || h->cmsg_level!=SOL_SOCKET || h->cmsg_type!=SCM_RIGHTS || h->cmsg_len!=CMSG_LEN(sizeof(fd))) return -1;
    memcpy(&fd,CMSG_DATA(h),sizeof(fd));
    return fd;
}

static int send_semaphore(struct context *c,VkSemaphore semaphore,VkExternalSemaphoreHandleTypeFlagBits type) {
    PFN_vkGetSemaphoreFdKHR get=(PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(c->device,"vkGetSemaphoreFdKHR");
    if (!get) FAIL("missing vkGetSemaphoreFdKHR");
    VkSemaphoreGetFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,.semaphore=semaphore,.handleType=type};
    int fd=-2;
    CHECK(get(c->device,&info,&fd));
    if (fd<0 && !(type==SYNC_FD && fd==-1)) FAIL("invalid semaphore fd");
    /* A native SYNC_FD driver may export -1 when already signaled. Use an
     * explicit marker so a missing ancillary fd is never treated as success. */
    if (type==SYNC_FD && send(c->sock,fd<0 ? "S" : "F",1,MSG_NOSIGNAL)!=1) FAIL("sending sync marker");
    if (fd<0) return 0;
    struct allocation empty={0};
    int r=pass_fd(c->sock,fd,&empty);
    close(fd);
    if (r) FAIL("sending semaphore fd");
    return 0;
}
static int receive_semaphore(struct context *c,VkSemaphore semaphore,VkExternalSemaphoreHandleTypeFlagBits type) {
    PFN_vkImportSemaphoreFdKHR imp=(PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(c->device,"vkImportSemaphoreFdKHR");
    if (!imp) FAIL("missing vkImportSemaphoreFdKHR");
    char marker='F';
    if (type==SYNC_FD && (recv(c->sock,&marker,1,0)!=1 || (marker!='S' && marker!='F'))) FAIL("invalid sync marker");
    int fd=-1;
    if (marker=='F') {
        struct allocation empty={0};
        fd=pass_fd(c->sock,-1,&empty);
        if (fd<0) FAIL("receiving semaphore fd");
    }
    VkImportSemaphoreFdInfoKHR info={.sType=VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore=semaphore,.handleType=type,.fd=fd,.flags=type==SYNC_FD ? VK_SEMAPHORE_IMPORT_TEMPORARY_BIT : 0};
    CHECK(imp(c->device,&info));
    return 0;
}

/* The two halves of the private staging buffer never overlap. Each row has
 * five extra texels so a tight-row copy or a write past the edge is visible. */
static uint32_t pixel(VkFormat format,uint32_t x,uint32_t y,uint32_t phase,uint32_t plane) {
    if (reference && phase==1) {
        uint32_t r=0;
        memcpy(&r,reference+(plane ? 320*240 : 0)+320*y+(x<<plane),1u<<plane);
        return r;
    }
    uint32_t p=(phase<<24)|(y<<12)|x;
    p^=plane*0x7654321u;
    p*=0x9e3779b1u;
    p^=p>>16;
    /* P010 components carry the ten most significant bits in each word. */
    return format==P010 ? p&0xffc0ffc0u : p;
}
static int staging(struct context *c,VkPhysicalDevice gpu,uint32_t phase) {
    const unsigned count=planes(c->format);
    for (unsigned i=0;i<count;++i) {
        const uint32_t w=c->extent.width>>!!i,h=c->extent.height>>!!i;
        /* Row lengths and extents count plane texels, not bytes or luma pixels. */
        c->texel_bytes[i]=count==1 ? 4 : (c->format==P010 ? 2u : 1u)*(i && count==2 ? 2u : 1u);
        c->regions[i]=(VkBufferImageCopy){.bufferRowLength=w+5,.bufferOffset=c->frame,
            .imageSubresource={count==1 ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_PLANE_0_BIT<<i,0,0,1},
            .imageExtent={w,h,1}};
        c->frame+=((w+5)*h*c->texel_bytes[i]+3u)&~3u;
    }
    VkBufferCreateInfo bc={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=2*c->frame,
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    CHECK(vkCreateBuffer(c->device,&bc,NULL,&c->staging));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c->device,c->staging,&req);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(gpu,&mp);
    VkMemoryPropertyFlags flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t i=0;
    while (i<mp.memoryTypeCount && (!(req.memoryTypeBits&(1u<<i)) || (mp.memoryTypes[i].propertyFlags&flags)!=flags)) ++i;
    if (i==mp.memoryTypeCount) FAIL("no coherent staging memory");
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=i};
    CHECK(vkAllocateMemory(c->device,&ai,NULL,&c->host));
    CHECK(vkBindBufferMemory(c->device,c->staging,c->host,0));
    uint8_t *bytes;
    CHECK(vkMapMemory(c->device,c->host,0,2*c->frame,0,(void **)&bytes));
    memset(bytes,~PAD,c->frame);
    memset(bytes+c->frame,PAD,c->frame);
    if (reference && phase==1) {
        const struct uml_nv12_layout src={{0,320*240},{320,320},320*240*3/2};
        const struct uml_nv12_layout dst={{0,c->regions[1].bufferOffset},
            {c->regions[0].bufferRowLength,2*c->regions[1].bufferRowLength},c->frame};
        if (uml_prime_nv12(3,&src,bytes,&dst,320,240,false)) { perror("DMA-BUF staging"); return 1; }
    } else for (unsigned k=0;k<count;++k) {
        const VkBufferImageCopy *p=&c->regions[k];
        uint32_t size=c->texel_bytes[k];
        for (uint32_t y=0;y<p->imageExtent.height;++y) for (uint32_t x=0;x<p->imageExtent.width;++x) {
            uint32_t sample=pixel(c->format,x,y,phase,k);
            memcpy(bytes+p->bufferOffset+(y*p->bufferRowLength+x)*size,&sample,size);
        }
    }
    vkUnmapMemory(c->device,c->host);
    return 0;
}
static int verify(struct context *c,uint32_t phase) {
    uint8_t *bytes;
    CHECK(vkMapMemory(c->device,c->host,0,2*c->frame,0,(void **)&bytes));
    for (unsigned k=0;k<planes(c->format);++k) {
        const VkBufferImageCopy *p=&c->regions[k];
        uint32_t size=c->texel_bytes[k],mask=UINT32_MAX >> (8*(4-size));
        for (uint32_t y=0;y<p->imageExtent.height;++y) for (uint32_t x=0;x<p->bufferRowLength;++x) {
            bool data=x<p->imageExtent.width;
            uint32_t expected=data ? pixel(c->format,x,y,phase,k) : 0x01010101u*PAD,got=0;
            memcpy(&got,bytes+c->frame+p->bufferOffset+(y*p->bufferRowLength+x)*size,size);
            if (data && c->format==P010) got&=0xffc0ffc0u;
            if (got!=(expected&mask)) FAIL("phase %u plane %u at (%u,%u) got %08x expected %08x",phase,k,x,y,got,expected&mask);
        }
        if (planes(c->format)>1) printf("phase %u plane %u: %ux%u, %u bytes/texel verified\n",
            phase,k,p->imageExtent.width,p->imageExtent.height,size);
    }
    vkUnmapMemory(c->device,c->host);
    return 0;
}

/* Keep GENERAL on both sides of each external ownership transfer. Only the
 * original writer may discard contents with an UNDEFINED layout transition. */
static void barrier(struct context *c,VkCommandBuffer cmd,VkImageLayout old,VkImageLayout next,
                    VkAccessFlags src,VkAccessFlags dst,uint32_t from,uint32_t to) {
    VkImageMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.image=c->image,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},.oldLayout=old,.newLayout=next,
        .srcAccessMask=src,.dstAccessMask=dst,.srcQueueFamilyIndex=from,.dstQueueFamilyIndex=to};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&b);
}
static int submit(struct context *c,uint32_t read_phase,uint32_t write_phase) {
    VkCommandBufferAllocateInfo ca={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=c->pool,.commandBufferCount=1,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(c->device,&ca,&cmd));
    CHECK(vkBeginCommandBuffer(cmd,&(VkCommandBufferBeginInfo){.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
    const unsigned count=planes(c->format);
    const uint32_t local=VK_QUEUE_FAMILY_IGNORED,external=VK_QUEUE_FAMILY_EXTERNAL;
    const VkImageLayout general=VK_IMAGE_LAYOUT_GENERAL,src=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dst=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const VkAccessFlags read=VK_ACCESS_TRANSFER_READ_BIT,write=VK_ACCESS_TRANSFER_WRITE_BIT;
    if (read_phase) {
        barrier(c,cmd,general,general,0,read,external,c->family);
        barrier(c,cmd,general,src,0,read,local,local);
        VkBufferImageCopy readback[3];
        for (unsigned i=0;i<count;++i) {
            readback[i]=c->regions[i];
            readback[i].bufferOffset+=c->frame;
        }
        if (getenv("UML_VK_IMAGE_COPY2")) {
            VkBufferImageCopy2 regions[3];
            for (unsigned i=0;i<count;i++) {
                const VkBufferImageCopy *p=readback+i;
                regions[i]=(VkBufferImageCopy2){.sType=VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
                    .bufferOffset=p->bufferOffset,.bufferRowLength=p->bufferRowLength,
                    .bufferImageHeight=p->bufferImageHeight,.imageSubresource=p->imageSubresource,
                    .imageOffset=p->imageOffset,.imageExtent=p->imageExtent};
            }
            VkCopyImageToBufferInfo2 copy={.sType=VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2,
                .srcImage=c->image,.srcImageLayout=src,.dstBuffer=c->staging,.regionCount=count,.pRegions=regions};
            vkCmdCopyImageToBuffer2(cmd,&copy);
        } else vkCmdCopyImageToBuffer(cmd,c->image,src,c->staging,count,readback);
        VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=write,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,NULL,0,NULL);
    }
    if (write_phase) {
        barrier(c,cmd,read_phase ? src : VK_IMAGE_LAYOUT_UNDEFINED,dst,read_phase ? read : 0,write,local,local);
        vkCmdCopyBufferToImage(cmd,c->staging,c->image,dst,count,c->regions);
        barrier(c,cmd,dst,general,write,0,local,local);
        barrier(c,cmd,general,general,write,0,c->family,external);
    }
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo sub={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    uint64_t wait=read_phase,signal=write_phase;
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo timeline={.sType=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount=!!read_phase,.pWaitSemaphoreValues=&wait,
        .signalSemaphoreValueCount=!!write_phase,.pSignalSemaphoreValues=&signal};
    if (c->inbound && read_phase && receive_semaphore(c,c->inbound,SYNC_FD)) return 1;
    if (c->timeline || c->inbound) {
        if (c->timeline) sub.pNext=&timeline;
        sub.waitSemaphoreCount=!!read_phase; sub.pWaitDstStageMask=&stage;
        sub.pWaitSemaphores=c->timeline ? &c->timeline : &c->inbound;
        sub.signalSemaphoreCount=!!write_phase;
        sub.pSignalSemaphores=c->timeline ? &c->timeline : &c->outbound;
    }
    VkFence fence;
    CHECK(vkCreateFence(c->device,&(VkFenceCreateInfo){.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO},NULL,&fence));
    CHECK(vkQueueSubmit(c->queue,1,&sub,fence));
    /* Hand off the pending signal before waiting on the local cleanup fence. */
    if (c->outbound && write_phase && send_semaphore(c,c->outbound,SYNC_FD)) return 1;
    CHECK(vkWaitForFences(c->device,1,&fence,VK_TRUE,10000000000ull));
    vkDestroyFence(c->device,fence,NULL);
    vkFreeCommandBuffers(c->device,c->pool,1,&cmd);
    return read_phase ? verify(c,read_phase) : 0;
}

/* Only run on the UML ICD. Native Vulkan requires matching create parameters
 * and does not promise to reject this mismatch. Keep dimensions and format
 * unchanged so a size-only check cannot distinguish the two allocations. */
static int incompatible_import(VkDevice d,VkImageCreateInfo ci,VkMemoryAllocateInfo ai,const VkImportMemoryFdInfoKHR *im) {
    ci.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImage wrong;
    CHECK(vkCreateImage(d,&ci,NULL,&wrong));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(d,wrong,&req);
    if (req.size!=ai.allocationSize || !(req.memoryTypeBits&(1u<<ai.memoryTypeIndex)))
        FAIL("usage mismatch probe did not preserve allocation requirements");
    VkMemoryDedicatedAllocateInfo ded={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.image=wrong,.pNext=im};
    ai.pNext=&ded;
    VkDeviceMemory unexpected;
    VkResult r=vkAllocateMemory(d,&ai,NULL,&unexpected);
    if (r!=VK_ERROR_INVALID_EXTERNAL_HANDLE || fcntl(im->fd,F_GETFD)<0)
        FAIL("usage mismatch returned %d or consumed the fd",r);
    vkDestroyImage(d,wrong,NULL);
    return 0;
}

static int run(int sock,bool producer,VkFormat format,VkExtent3D extent,bool timeline,bool sync_fd,bool retry) {
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.apiVersion=VK_API_VERSION_1_4};
    VkInstanceCreateInfo ic={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic,NULL,&instance));
    uint32_t n=1;
    VkPhysicalDevice gpu;
    VkResult result=vkEnumeratePhysicalDevices(instance,&n,&gpu);
    if (!n || (result && result!=VK_INCOMPLETE)) FAIL("no physical device, result=%d",result);
    VkPhysicalDeviceExternalImageFormatInfo external={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,.handleType=OPAQUE};
    VkPhysicalDeviceImageFormatInfo2 fi={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,.pNext=&external,
        .format=format,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=USAGE};
    VkSamplerYcbcrConversionImageFormatProperties ycbcr={.sType=VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_IMAGE_FORMAT_PROPERTIES};
    VkExternalImageFormatProperties ep={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,.pNext=planes(format)>1 ? &ycbcr : NULL};
    VkImageFormatProperties2 fp={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,.pNext=&ep};
    result=vkGetPhysicalDeviceImageFormatProperties2(gpu,&fi,&fp);
    if (result && result!=VK_ERROR_FORMAT_NOT_SUPPORTED) FAIL("external image query returned %d",result);
    VkExternalMemoryProperties props=ep.externalMemoryProperties;
    uint32_t required=VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    if (result || (props.externalMemoryFeatures&required)!=required || !(props.compatibleHandleTypes&OPAQUE)) {
        fprintf(stderr,"OPAQUE_FD image unsupported, format=%u features=%u\n",format,props.externalMemoryFeatures);
        vkDestroyInstance(instance,NULL); return 77;
    }
    VkImageFormatProperties limits=fp.imageFormatProperties;
    if (planes(format)>1) {
        if (!ycbcr.combinedImageSamplerDescriptorCount) FAIL("missing YCbCr descriptor count");
        if (producer) printf("format=%u combinedImageSamplerDescriptorCount=%u\n",format,ycbcr.combinedImageSamplerDescriptorCount);
    }
    if (limits.maxExtent.width<extent.width || limits.maxExtent.height<extent.height || !limits.maxExtent.depth ||
        !limits.maxMipLevels || !limits.maxArrayLayers || !(limits.sampleCounts&VK_SAMPLE_COUNT_1_BIT)) FAIL("image exceeds format limits");
    VkSemaphoreTypeCreateInfo type={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE};
    VkPhysicalDeviceTimelineSemaphoreFeatures tf={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    if (timeline || sync_fd) {
        VkPhysicalDeviceFeatures2 features={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&tf};
        if (timeline) vkGetPhysicalDeviceFeatures2(gpu,&features);
        VkPhysicalDeviceExternalSemaphoreInfo si={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
            .pNext=timeline ? &type : NULL,.handleType=timeline ? SEM_FD : SYNC_FD};
        VkExternalSemaphoreProperties sp={.sType=VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        vkGetPhysicalDeviceExternalSemaphoreProperties(gpu,&si,&sp);
        uint32_t need=VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT;
        if ((timeline && !tf.timelineSemaphore) || (sp.externalSemaphoreFeatures&need)!=need || !(sp.compatibleHandleTypes&si.handleType)) {
            if (producer) fprintf(stderr,"%s unsupported\n",timeline ? "OPAQUE_FD timeline" : "SYNC_FD binary semaphore");
            vkDestroyInstance(instance,NULL); return 77;
        }
    }
    VkQueueFamilyProperties families[32];
    n=32; vkGetPhysicalDeviceQueueFamilyProperties(gpu,&n,families);
    uint32_t family=0;
    while (family<n && !(families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) ++family;
    if (family==n) FAIL("no graphics family");
    float priority=1;
    VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,
        .queueCount=1,.pQueuePriorities=&priority};
    const char *extensions[]={VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME};
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=timeline ? &tf : NULL,
        .queueCreateInfoCount=1,.pQueueCreateInfos=&q,.enabledExtensionCount=(timeline || sync_fd) ? 2 : 1,.ppEnabledExtensionNames=extensions};
    VkDevice d;
    CHECK(vkCreateDevice(gpu,&dc,NULL,&d));
    struct context c={.device=d,.family=family,.extent=extent,.sock=sock,.format=format};
    vkGetDeviceQueue(d,family,0,&c.queue);
    VkCommandPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family};
    CHECK(vkCreateCommandPool(d,&pc,NULL,&c.pool));
    if (staging(&c,gpu,producer ? 1 : 2)) return 1;
    if (timeline || sync_fd) {
        VkExportSemaphoreCreateInfo se={.sType=VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .pNext=timeline ? &type : NULL,.handleTypes=timeline ? SEM_FD : SYNC_FD};
        VkSemaphoreCreateInfo sc={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,.pNext=&se};
        if (timeline) {
            if (!producer) sc.pNext=&type;
            CHECK(vkCreateSemaphore(d,&sc,NULL,&c.timeline));
            if (producer ? send_semaphore(&c,c.timeline,SEM_FD) : receive_semaphore(&c,c.timeline,SEM_FD)) return 1;
        } else {
            CHECK(vkCreateSemaphore(d,&sc,NULL,&c.outbound));
            sc.pNext=NULL;
            CHECK(vkCreateSemaphore(d,&sc,NULL,&c.inbound));
        }
    }

    VkExternalMemoryImageCreateInfo ei={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,.handleTypes=OPAQUE};
    VkImageCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.pNext=&ei,.format=format,.extent=extent,
        .imageType=fi.type,.tiling=fi.tiling,.usage=fi.usage,.samples=VK_SAMPLE_COUNT_1_BIT,.mipLevels=1,.arrayLayers=1,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
    CHECK(vkCreateImage(d,&ci,NULL,&c.image));
    VkImageMemoryRequirementsInfo2 ri={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,.image=c.image};
    VkMemoryDedicatedRequirements dr={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 req={.sType=VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,.pNext=&dr};
    vkGetImageMemoryRequirements2(d,&ri,&req);
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(d,c.image,&r);
    if (!r.memoryTypeBits || !r.size || !r.alignment || r.size!=req.memoryRequirements.size ||
        r.alignment!=req.memoryRequirements.alignment || r.memoryTypeBits!=req.memoryRequirements.memoryTypeBits)
        FAIL("inconsistent image memory requirements");
    if ((props.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT) && !dr.requiresDedicatedAllocation)
        FAIL("dedicated-only image missing dedicated requirement");
    struct allocation a={.size=r.size,.type=__builtin_ctz(r.memoryTypeBits)};
    VkExportMemoryAllocateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,.handleTypes=OPAQUE};
    VkImportMemoryFdInfoKHR im={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,.handleType=OPAQUE};
    if (!producer) {
        im.fd=pass_fd(sock,-1,&a);
        if (im.fd<0 || a.size!=r.size || a.type>=32 || !(r.memoryTypeBits&(1u<<a.type))) FAIL("incompatible external allocation");
    }
    VkMemoryDedicatedAllocateInfo ded={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.image=c.image,
        .pNext=producer ? (const void *)&ex : (const void *)&im};
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&ded,.allocationSize=a.size,.memoryTypeIndex=a.type};
    VkDeviceMemory memory;
    if (!producer && retry && incompatible_import(d,ci,ai,&im)) return 1;
    CHECK(vkAllocateMemory(d,&ai,NULL,&memory));
    CHECK(vkBindImageMemory(d,c.image,memory,0));
    if (producer) {
        if (!timeline && !sync_fd && submit(&c,0,1)) return 1;
        PFN_vkGetMemoryFdKHR get=(PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(d,"vkGetMemoryFdKHR");
        if (!get) FAIL("missing vkGetMemoryFdKHR");
        VkMemoryGetFdInfoKHR gi={.sType=VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,.memory=memory,.handleType=OPAQUE};
        int fd=-1;
        CHECK(get(d,&gi,&fd));
        if (fd<0 || pass_fd(sock,fd,&a)) FAIL("sending image fd");
        close(fd);
        if (!sync_fd) {
            char ack;
            if (recv(sock,&ack,1,0)!=1 || ack!=(timeline ? 'R' : 'D')) FAIL("missing consumer acknowledgement");
            if (timeline) usleep(50000); /* Let the consumer queue its wait on value 1 first. */
        }
        if ((timeline || sync_fd) && submit(&c,0,1)) return 1;
        if (submit(&c,2,0)) return 1;
    } else {
        if (timeline && send(sock,"R",1,MSG_NOSIGNAL)!=1) FAIL("sending ready");
        if (submit(&c,1,2)) return 1;
        if (!timeline && !sync_fd && send(sock,"D",1,MSG_NOSIGNAL)!=1) FAIL("sending completion");
    }
    if (timeline) {
        uint64_t value;
        CHECK(vkGetSemaphoreCounterValue(d,c.timeline,&value));
        if (value!=2) FAIL("timeline did not reach 2");
        vkDestroySemaphore(d,c.timeline,NULL);
    } else if (sync_fd) {
        vkDestroySemaphore(d,c.inbound,NULL);
        vkDestroySemaphore(d,c.outbound,NULL);
    }
    vkDestroyCommandPool(d,c.pool,NULL);
    vkDestroyImage(d,c.image,NULL); vkFreeMemory(d,memory,NULL);
    vkDestroyBuffer(d,c.staging,NULL); vkFreeMemory(d,c.host,NULL);
    vkDestroyDevice(d,NULL); vkDestroyInstance(instance,NULL);
    return 0;
}

static uint32_t dimension(const char *s) {
    char *end;
    unsigned long x=strtoul(s,&end,10);
    return *end || x>4096 ? 0 : (uint32_t)x;
}
int main(int argc,char **argv) {
    const char *name=argc>1 ? argv[1] : "rgba";
    VkFormat format=!strcmp(name,"rgba") ? VK_FORMAT_R8G8B8A8_UNORM : !strcmp(name,"bgra") ? VK_FORMAT_B8G8R8A8_UNORM :
                    !strcmp(name,"nv12") ? NV12 : !strcmp(name,"i420") ? I420 : !strcmp(name,"p010") ? P010 : VK_FORMAT_UNDEFINED;
    VkExtent3D extent=planes(format)>1 ? (VkExtent3D){130,74,1} : (VkExtent3D){127,73,1};
    if (argc==4) extent=(VkExtent3D){dimension(argv[2]),dimension(argv[3]),1};
    if ((argc!=1 && argc!=2 && argc!=4) || format==VK_FORMAT_UNDEFINED || !extent.width || !extent.height ||
        (planes(format)>1 && ((extent.width|extent.height)&1)) || (extent.width+5)*extent.height>4096*4096)
        FAIL("usage: image-test [rgba|bgra|nv12|i420|p010 [width height]] (even YUV dimensions, staging <=128 MiB)");
    if (getenv("UML_TEST_VA_PRIME")) {
        if (format!=NV12 || extent.width!=320 || extent.height!=240) FAIL("expected nv12 320 240");
        const struct uml_nv12_layout p={{0,320*240},{320,320},320*240*3/2};
        reference=malloc(p.bytes);
        if (uml_prime_nv12(3,&p,reference,&p,320,240,false)) { perror("reading DMA-BUF"); return 1; }
    }
    bool timeline=getenv("UML_VK_EXTERNAL_SEMAPHORE")!=NULL;
    bool sync_fd=getenv("UML_VK_IMAGE_SYNC_FD")!=NULL;
    if (timeline && sync_fd) FAIL("select timeline or SYNC_FD, not both");
    bool retry=getenv("UML_VK_IMAGE_RETRY")!=NULL;
    int pair[2];
    if (socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,pair)) FAIL("socketpair");
    pid_t child=fork(); /* No loader state, driver threads or Vulkan objects inherited. */
    if (child<0) FAIL("fork");
    close(pair[!child]);
    int r=run(pair[!!child],child!=0,format,extent,timeline,sync_fd,retry);
    close(pair[!!child]);
    free(reference);
    if (!child) return r;
    int status;
    if (waitpid(child,&status,0)!=child || !WIFEXITED(status)) FAIL("consumer failed");
    if (r || WEXITSTATUS(status)) return r ? r : WEXITSTATUS(status);
    if (retry) puts("OPAQUE_FD image: incompatible usage rejected, same fd successfully retried");
    printf("OPAQUE_FD dedicated image %s %ux%u: %u pixels each way, row padding, external ownership and %s verified\n",
           name,extent.width,extent.height,extent.width*extent.height,timeline ? "timeline=2" : sync_fd ? "SYNC_FD x2" : "fence+IPC");
    return 0;
}
