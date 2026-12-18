/* Standard loader regression for large persistent mappings and independent
 * threads waiting and signalling through the same UML connection. */
#include <vulkan/vulkan.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(expr) do { VkResult r_ = (expr); if (r_) { fprintf(stderr,"line %d: %s returned %d\n",__LINE__,#expr,r_); return 1; } } while (0)
#include "lifetime.h"
struct job { VkDevice device; VkQueue producer; VkSemaphore sem; PFN_vkSignalSemaphore signal; VkResult result; };
static void *signal_later(void *data) {
    struct job *j = data;
    nanosleep(&(struct timespec){.tv_nsec=50000000}, NULL);
    if (j->producer) {
        uint64_t value = 3;
        VkTimelineSemaphoreSubmitInfo timeline = {.sType=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
            .signalSemaphoreValueCount=1,.pSignalSemaphoreValues=&value};
        VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.pNext=&timeline,
            .signalSemaphoreCount=1,.pSignalSemaphores=&j->sem};
        j->result = vkQueueSubmit(j->producer,1,&submit,VK_NULL_HANDLE);
        return NULL;
    }
    VkSemaphoreSignalInfo info = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore=j->sem, .value=3};
    j->result = j->signal(j->device, &info);
    return NULL;
}
static int timeline_test(VkDevice d) {
    struct job j = {.device=d, .signal=(PFN_vkSignalSemaphore)vkGetDeviceProcAddr(d, "vkSignalSemaphore")};
    PFN_vkWaitSemaphores wait = (PFN_vkWaitSemaphores)vkGetDeviceProcAddr(d, "vkWaitSemaphores");
    if (!wait || !j.signal) { fputs("missing semaphore entry point\n", stderr); return 2; }
    VkSemaphoreTypeCreateInfo type = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,.pNext=&type};
    CHECK(vkCreateSemaphore(d, &ci, NULL, &j.sem));
    uint64_t value = 3;
    VkSemaphoreWaitInfo info = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount=1, .pSemaphores=&j.sem, .pValues=&value};
    VkResult poll = wait(d, &info, 0);
    VkResult finite = wait(d, &info, 10000000);
    if (poll != VK_TIMEOUT || finite != VK_TIMEOUT) {
        fprintf(stderr, "expected VK_TIMEOUT, poll=%d finite=%d\n", poll, finite);
        return 3;
    }
    pthread_t thread;
    if (pthread_create(&thread, NULL, signal_later, &j)) { fputs("pthread_create failed\n", stderr); return 4; }
    VkResult result = wait(d, &info, 3000000000ull);
    pthread_join(thread, NULL);
    CHECK(j.result);
    CHECK(result);
    vkDestroySemaphore(d, j.sem, NULL);
    puts("timeline: timeouts and concurrent signal passed");
    return 0;
}
/* An idle wait must leave the connection usable by a signal from another
 * thread. A still-unsignalled fence also catches a premature idle return. */
static int test_idle(VkDevice d, VkQueue q, int whole_device, VkQueue producer) {
    struct job j = {.device=d, .producer=producer, .signal=(PFN_vkSignalSemaphore)vkGetDeviceProcAddr(d, "vkSignalSemaphore")};
    VkSemaphoreTypeCreateInfo type = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo sc = {.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,.pNext=&type};
    VkFenceCreateInfo fc = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateSemaphore(d, &sc, NULL, &j.sem));
    CHECK(vkCreateFence(d, &fc, NULL, &fence));
    uint64_t value = 3;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo timeline = {.sType=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount=1, .pWaitSemaphoreValues=&value};
    VkSubmitInfo sub = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext=&timeline,
        .waitSemaphoreCount=1, .pWaitSemaphores=&j.sem, .pWaitDstStageMask=&stage};
    CHECK(vkQueueSubmit(q, 1, &sub, fence));
    if (vkGetFenceStatus(d, fence) != VK_NOT_READY) return 2;
    if (!producer) fprintf(stderr, "pending %s idle before delayed signal\n", whole_device ? "device" : "queue");
    pthread_t thread;
    if (pthread_create(&thread, NULL, signal_later, &j)) return 3;
    VkResult result = whole_device ? vkDeviceWaitIdle(d) : vkQueueWaitIdle(q);
    VkResult completed = vkGetFenceStatus(d, fence);
    pthread_join(thread, NULL);
    CHECK(j.result);
    CHECK(result);
    CHECK(completed);
    if (producer) CHECK(vkQueueWaitIdle(producer));
    vkDestroyFence(d, fence, NULL);
    vkDestroySemaphore(d, j.sem, NULL);
    return 0;
}
static int compare_properties(VkPhysicalDevice gpu) {
    VkPhysicalDeviceVulkan14Properties a14 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_PROPERTIES};
    VkPhysicalDeviceVulkan13Properties a13 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES,.pNext=&a14};
    VkPhysicalDeviceVulkan12Properties a12 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES,.pNext=&a13};
    VkPhysicalDeviceVulkan11Properties a11 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES,.pNext=&a12};
    VkPhysicalDeviceProperties2 p = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&a11};
    vkGetPhysicalDeviceProperties2(gpu,&p);
    VkPhysicalDevicePushDescriptorProperties push = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES};
    VkPhysicalDeviceMaintenance4Properties m4 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES,.pNext=&push};
    VkPhysicalDeviceDriverProperties driver = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,.pNext=&m4};
    VkPhysicalDeviceMaintenance3Properties m3 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES,.pNext=&driver};
    VkPhysicalDeviceMultiviewProperties views = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES,.pNext=&m3};
    VkPhysicalDeviceSubgroupProperties group = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES,.pNext=&views};
    VkPhysicalDeviceIDProperties id = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,.pNext=&group};
    p.pNext = &id;
    vkGetPhysicalDeviceProperties2(gpu,&p);
    if (!a11.maxMemoryAllocationSize || !a11.maxMultiviewViewCount || !a11.subgroupSize ||
        a11.maxMemoryAllocationSize != m3.maxMemoryAllocationSize || a11.maxMultiviewViewCount != views.maxMultiviewViewCount ||
        a11.subgroupSize != group.subgroupSize || memcmp(id.deviceUUID,a11.deviceUUID,VK_UUID_SIZE) ||
        strncmp(driver.driverName,a12.driverName,VK_MAX_DRIVER_NAME_SIZE) || driver.driverID != a12.driverID ||
        m4.maxBufferSize != a13.maxBufferSize || push.maxPushDescriptors != a14.maxPushDescriptors ||
        a11.pNext != &a12 || id.pNext != &group || m4.pNext != &push) return 1;
    printf("aggregate properties match: views=%u subgroup=%u push=%u\n",views.maxMultiviewViewCount,group.subgroupSize,push.maxPushDescriptors);
    return 0;
}
/* Keep the source mapped across GPU writes. A fence makes the writes
 * complete, but is not a guest invalidate. Read back through a second buffer. */
static int explicit_test(VkPhysicalDevice gpu, VkDevice d, VkQueue q, uint32_t family) {
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceProperties(gpu, &props);
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    VkDeviceSize atom = props.limits.nonCoherentAtomSize;
    if (atom < 4096) atom = 4096;
    const VkDeviceSize size = 4*atom;
    VkBuffer buffers[2];
    VkDeviceMemory memory[2];
    uint8_t *ptr[2];
    for (int i=0; i<2; ++i) {
        VkBufferCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=size,
            .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        CHECK(vkCreateBuffer(d,&ci,NULL,&buffers[i]));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(d,buffers[i],&req);
        uint32_t t = 0;
        for (; t<mp.memoryTypeCount; ++t) {
            VkMemoryPropertyFlags flags = mp.memoryTypes[t].propertyFlags;
            if ((req.memoryTypeBits & (1u<<t)) && (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                !(flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) break;
        }
        if (t==mp.memoryTypeCount) {
            vkDestroyBuffer(d,buffers[i],NULL);
            if (i) return 2;
            puts("explicit flush skipped: no non-coherent host-visible heap");
            return 0;
        }
        VkMemoryAllocateInfo ai = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize=req.size,.memoryTypeIndex=t};
        CHECK(vkAllocateMemory(d,&ai,NULL,&memory[i]));
        CHECK(vkBindBufferMemory(d,buffers[i],memory[i],0));
        CHECK(vkMapMemory(d,memory[i],0,size,0,(void **)&ptr[i]));
    }
    VkCommandPoolCreateInfo pc = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(d,&pc,NULL,&pool));
    VkCommandBufferAllocateInfo ca = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool,.commandBufferCount=2,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkCommandBuffer cmd[2];
    CHECK(vkAllocateCommandBuffers(d,&ca,cmd));
    VkFenceCreateInfo fc = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(d,&fc,NULL,&fence));
    for (int i=0; i<2; ++i) {
        VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd[i], &begin));
        if (i) vkCmdCopyBuffer(cmd[i],buffers[0],buffers[1],1,&(VkBufferCopy){0,0,size});
        else vkCmdFillBuffer(cmd[i],buffers[0],0,size,0x01010101u);
        VkMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask=VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT};
        vkCmdPipelineBarrier(cmd[i],VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&barrier,0,NULL,0,NULL);
        CHECK(vkEndCommandBuffer(cmd[i]));
    }
    for (int test=0; test<4; ++test) {
        VkDeviceSize start = test<2 ? 0 : atom, len = test<2 ? size : 2*atom;
        VkMappedMemoryRange range = {.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory=memory[0],.offset=0,.size=size};
        memset(ptr[0],0,size);
        CHECK(vkFlushMappedMemoryRanges(d,1,&range));
        for (int i=0; i<2; ++i) {
            VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd[i]};
            CHECK(vkQueueSubmit(q,1,&submit,fence));
            CHECK(vkWaitForFences(d,1,&fence,VK_TRUE,UINT64_MAX));
            CHECK(vkResetFences(d,1,&fence));
            if (!i) {
                if (test==3) CHECK(vkInvalidateMappedMemoryRanges(d,1,&range));
                memset(ptr[0]+start,(test%2)*2,len);
                range.offset=start;
                range.size=len;
                CHECK(vkFlushMappedMemoryRanges(d,1,&range));
            }
        }
        range.memory=memory[1]; range.offset=0; range.size=size;
        CHECK(vkInvalidateMappedMemoryRanges(d,1,&range));
        for (size_t j=0; j<size; ++j) {
            if (ptr[1][j] != (j>=start && j<start+len ? (test%2)*2 : 1)) {
                fprintf(stderr,"explicit flush case %d mismatch at %zu\n",test,j);
                return 3;
            }
        }
    }
    vkDestroyFence(d,fence,NULL);
    vkDestroyCommandPool(d,pool,NULL);
    for (int i=0;i<2;++i) {
        vkUnmapMemory(d,memory[i]);
        vkDestroyBuffer(d,buffers[i],NULL);
        vkFreeMemory(d,memory[i],NULL);
    }
    puts("non-coherent GPU fill, CPU overwrite, partial flush and independent GPU copy passed");
    return 0;
}

int main(void) {
    const int modern = getenv("UML_VK_API") && !strcmp(getenv("UML_VK_API"), "1.4");
    VkApplicationInfo app = {.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .apiVersion=modern ? VK_API_VERSION_1_4 : VK_API_VERSION_1_1};
    VkInstanceCreateInfo ic = {.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo=&app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic, NULL, &instance));
    uint32_t n = 1;
    VkPhysicalDevice gpu;
    CHECK(vkEnumeratePhysicalDevices(instance, &n, &gpu));
    VkQueueFamilyProperties families[32];
    n = 32;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families);
    uint32_t family = 0;
    while (family < n && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++family;
    if (family == n) return 2;
    float priorities[2] = {1,1};
    uint32_t count = modern && families[family].queueCount > 1 ? 2 : 1;
    VkDeviceQueueCreateInfo queue = {.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family, .queueCount=count, .pQueuePriorities=priorities};
    VkDeviceCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount=1, .pQueueCreateInfos=&queue};
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    VkPhysicalDevice8BitStorageFeatures storage = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES,
        .pNext=&timeline, .storageBuffer8BitAccess=42};
    VkPhysicalDeviceShaderFloat16Int8Features shader = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES,
        .pNext=&storage, .shaderFloat16=42};
    VkPhysicalDeviceScalarBlockLayoutFeatures scalar = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES,
        .pNext=&shader, .scalarBlockLayout=42};
    VkPhysicalDeviceMaintenance4Features m4 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES,.pNext=&scalar};
    VkPhysicalDeviceMaintenance5Features m5 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES,.pNext=&m4};
    VkPhysicalDevicePrivateDataFeatures pd = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES,.pNext=&m5};
    VkPhysicalDeviceHostImageCopyFeatures hc = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES,.pNext=&pd};
    VkPhysicalDeviceVulkan11Features f11 = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkDevice d;
    if (modern) {
        if (compare_properties(gpu)) return 16;
        VkPhysicalDeviceVulkan12Features all = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 caps = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&all};
        vkGetPhysicalDeviceFeatures2(gpu, &caps);
        caps.pNext = &f11;
        vkGetPhysicalDeviceFeatures2(gpu, &caps);
        VkPhysicalDeviceMultiviewFeatures views = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
        caps.pNext = &views;
        vkGetPhysicalDeviceFeatures2(gpu, &caps);
        if (views.multiview != f11.multiview || f11.protectedMemory) return 17;
        caps.pNext = &hc;
        vkGetPhysicalDeviceFeatures2(gpu, &caps);
        if (!timeline.timelineSemaphore || scalar.pNext != &shader || storage.pNext != &timeline ||
            storage.storageBuffer8BitAccess != all.storageBuffer8BitAccess || shader.shaderFloat16 != all.shaderFloat16 ||
            scalar.scalarBlockLayout != all.scalarBlockLayout) return 3;
        VkPhysicalDeviceBufferDeviceAddressFeatures address = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
            .bufferDeviceAddress=VK_TRUE, .bufferDeviceAddressMultiDevice=VK_TRUE};
        ci.pNext = &address;
        if (vkCreateDevice(gpu, &ci, NULL, &d) != VK_ERROR_FEATURE_NOT_PRESENT) return 4;
        if (!m4.maintenance4 || !m5.maintenance5 || !pd.privateData) return 12;
        f11 = (VkPhysicalDeviceVulkan11Features){.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
            .multiview=views.multiview, .pNext=&hc};
        ci.pNext = &f11;
    }
    CHECK(vkCreateDevice(gpu, &ci, NULL, &d));
    if (modern && timeline_test(d)) return 5;
    VkQueue q;
    vkGetDeviceQueue(d, family, 0, &q);
    if (explicit_test(gpu,d,q,family)) return 18;
    if (modern) {
        VkQueue last;
        vkGetDeviceQueue(d, family, count-1, &last);
        if (test_idle(d, q, 0, VK_NULL_HANDLE) || test_idle(d, last, 1, VK_NULL_HANDLE)) return 14;
        if (count == 2) {
            unsigned rounds = getenv("UML_VK_STRESS") ? 32 : 1;
            for (unsigned i=0; i<rounds; ++i)
                if (test_idle(d, i%2 ? q : last, 0, i%2 ? last : q)) return 15;
            printf("cross-queue: %u delayed timeline submits passed\n",rounds);
        }
        printf("timeline: queue and device idle passed (queue count %u)\n", count);
        int line = resources_test(instance, gpu, d, q);
        if (!line && hc.hostImageCopy) {
            line = host_copy_test(gpu, d, 0);
            if (!line) line = host_copy_test(gpu, d, 1);
        }
        else if (!hc.hostImageCopy) puts("hostImageCopy unavailable on this driver");
        if (line) { fprintf(stderr,"resource test failed at %d\n", line); return 13; }
    }
    if (getenv("UML_VK_STRESS") && exercise_pools(d, family, q)) return 11;
    const uint32_t base = 65536, size = (24u << 20) + base, first = base / 4, end = size / 4 - 1;
    VkBufferCreateInfo bc = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size=size,
        .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buf;
    CHECK(vkCreateBuffer(d, &bc, NULL, &buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d, buf, &req);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0;
    while (type < mp.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
           (mp.memoryTypes[type].propertyFlags & flags) != flags)) ++type;
    if (type == mp.memoryTypeCount) return 6;
    VkMemoryAllocateInfo ac = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize=req.size,.memoryTypeIndex=type};
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(d, &ac, NULL, &mem));
    CHECK(vkBindBufferMemory(d, buf, mem, 0));
    uint32_t *ptr;
    CHECK(vkMapMemory(d, mem, base, VK_WHOLE_SIZE, 0, (void **)&ptr));
    ptr[0] = 0x11223344;
    ptr[end-first] = 0x99887766;
    VkMappedMemoryRange range = {.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory=mem, .offset=base, .size=base};
    CHECK(vkFlushMappedMemoryRanges(d, 1, &range));
    VkCommandPoolCreateInfo pc = {.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex=family};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(d, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool, .commandBufferCount=1, .level=VK_COMMAND_BUFFER_LEVEL_PRIMARY};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(d, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    struct timespec start, stop;
    clock_gettime(CLOCK_MONOTONIC, &start);
    /* Non-overlapping writes cross both count and byte limits. End must
     * flush the final short group, even across the direct large update. */
    for (uint32_t i=0; i<512; ++i)
        vkCmdFillBuffer(cmd, buf, base+4096+i*4, 4, 0xffff0000u+i);
    uint32_t bulk[16384];
    for (uint32_t i=0; i<16384; ++i) bulk[i] = 0xabcd0000u+i;
    vkCmdUpdateBuffer(cmd, buf, base*2, sizeof(bulk), bulk);
    const VkBufferCopy copies[] = {{base,base+8,4}, {size-4,base+12,4}};
    vkCmdCopyBuffer(cmd, buf, buf, 2, copies);
    VkMemoryBarrier barrier = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    clock_gettime(CLOCK_MONOTONIC, &stop);
    printf("record 515 commands %.3f ms\n", (stop.tv_sec-start.tv_sec)*1000. + (stop.tv_nsec-start.tv_nsec)/1e6);
    VkSubmitInfo submit = {.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount=1, .pCommandBuffers=&cmd};
    VkFenceCreateInfo fc = {.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(d, &fc, NULL, &fence));
    CHECK(vkQueueSubmit(q, 1, &submit, fence));
    ptr[1] = 0x55667788;
    CHECK(vkWaitForFences(d, 1, &fence, VK_TRUE, UINT64_MAX));
    for (uint32_t i=0; i<512; ++i) if (ptr[1024+i] != 0xffff0000u+i) return 9;
    if (memcmp(ptr+first, bulk, sizeof(bulk))) return 10;
    if (ptr[1] != 0x55667788 || ptr[2] != 0x11223344 || ptr[3] != 0x99887766) return 7;
    CHECK(vkFlushMappedMemoryRanges(d, 1, &range));
    CHECK(vkInvalidateMappedMemoryRanges(d, 1, &range));
    vkUnmapMemory(d, mem);
    CHECK(vkMapMemory(d, mem, base, 19, 0, (void **)&ptr));
    if (ptr[1] != 0x55667788 || ptr[2] != 0x11223344 || ptr[3] != 0x99887766) return 8;
    vkUnmapMemory(d, mem);
    vkDestroyFence(d, fence, NULL);
    vkDestroyCommandPool(d, pool, NULL);
    vkDestroyBuffer(d, buf, NULL);
    vkFreeMemory(d, mem, NULL);
    vkDestroyDevice(d, NULL);
    vkDestroyInstance(instance, NULL);
    puts("24 MiB nonzero offset, partial flush, GPU copy, same-page merge and short remap passed");
    return 0;
}
