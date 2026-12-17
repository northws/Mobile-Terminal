/* Cross-process images have identical create parameters and a dedicated
 * allocation on both sides. Android imports the same gralloc allocation into
 * both devices. FD backends use their native opaque image representation.
 * Preserve application layout barriers and VK_QUEUE_FAMILY_EXTERNAL: both
 * Vulkan instances use the same physical device and driver, even for AHB. */
static bool shared_yuv(VkFormat f) {
    return f==VK_FORMAT_G8_B8R8_2PLANE_420_UNORM || f==VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM ||
           f==VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16;
}
#ifdef __ANDROID__
static uint32_t shared_ahb_format(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM: return AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM;
    /* YUV_420_888 does not specify the chroma layout. Verify it below. */
    case VK_FORMAT_G8_B8R8_2PLANE_420_UNORM:
    case VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM: return AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
    case VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16: return AHARDWAREBUFFER_FORMAT_YCbCr_P010;
    default: return 0;
    }
}
static VkResult shared_ahb_req(VkDevice d, AHardwareBuffer *buffer,struct ext_image_desc desc,VkMemoryRequirements *req) {
    AHardwareBuffer_Desc actual={0};
    AHardwareBuffer_describe(buffer,&actual);
    if (actual.width!=desc.width || actual.height!=desc.height || actual.layers!=1 ||
        actual.format!=shared_ahb_format(desc.format) || !(actual.usage&AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE))
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID get=EXT_PROC(d,vkGetAndroidHardwareBufferPropertiesANDROID);
    if (!get) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkAndroidHardwareBufferFormatPropertiesANDROID fmt={.sType=VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID p={.sType=VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,.pNext=&fmt};
    VkResult r=get(d,buffer,&p);
    if (r) return r;
    /* An implementation-defined externalFormat has no portable plane
     * aspects. Never infer NV12 vs I420 from stride, plane count or size. */
    if (!p.allocationSize || !p.memoryTypeBits || fmt.format==VK_FORMAT_UNDEFINED || fmt.format!=desc.format)
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    /* Dedicated offsets must be zero. Size and memory types come from the
     * actual imported AHB, never an unbound vkGetImageMemoryRequirements. */
    *req=(VkMemoryRequirements){p.allocationSize,1,p.memoryTypeBits};
    return VK_SUCCESS;
}
/* Before advertising YUV sharing, check a real allocation. The query can
 * precede the application's first device, so use a private device if needed.
 * Do not route that device through the scanout registration path. */
static bool probe_ahb_yuv(VkPhysicalDevice gpu,struct ext_image_desc desc,uint64_t usage) {
    desc.width=desc.height=128;
    AHardwareBuffer_Desc a={.width=desc.width,.height=desc.height,.layers=1,
        .format=shared_ahb_format(desc.format),.usage=usage};
    AHardwareBuffer *buffer=NULL;
    if (!AHardwareBuffer_isSupported(&a) || AHardwareBuffer_allocate(&a,&buffer)) return false;
    VkDevice d=VK_NULL_HANDLE;
    for (unsigned i=1;i<next;++i) {
        if (table[i].type==T_VkDevice && table[i].gpu==gpu && table[i].external==EXT_AHB && table[i].handle) {
            d=(VkDevice)table[i].handle;
            break;
        }
    }
    bool temporary=!d;
    if (temporary) {
        float priority=0;
        VkDeviceQueueCreateInfo q={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueCount=1,.pQueuePriorities=&priority};
        const char *extensions[]={VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
                                  VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME};
        VkDeviceCreateInfo info={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&q,
            .enabledExtensionCount=2,.ppEnabledExtensionNames=extensions};
        if (DRIVER(vkCreateDevice)(gpu,&info,NULL,&d)) d=VK_NULL_HANDLE;
    }
    VkMemoryRequirements req;
    bool ok=d && !shared_ahb_req(d,buffer,desc,&req);
    if (d && temporary) DRIVER(vkDestroyDevice)(d,NULL);
    AHardwareBuffer_release(buffer);
    return ok;
}
#endif
static VkResult image_limits(VkPhysicalDevice gpu,VkExternalMemoryHandleTypeFlagBits type,
        struct ext_image_desc desc,VkImageFormatProperties *limits,VkImageUsageFlags *usage,uint64_t *native_usage,
        uint32_t *conversion_count) {
    if (!type || !desc.usage || (desc.usage & ~(UML_WSI_USAGE|VK_IMAGE_USAGE_STORAGE_BIT)))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    *usage=desc.usage;
    *native_usage=0;
    const bool yuv=shared_yuv(desc.format);
    if (yuv && (desc.usage&~(VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT)))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkSamplerYcbcrConversionImageFormatProperties conversion={
        .sType=VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_IMAGE_FORMAT_PROPERTIES};
    VkExternalImageFormatProperties caps={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
        .pNext=yuv ? &conversion : NULL};
    VkExternalMemoryFeatureFlags needed=VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT;
#ifdef __ANDROID__
    VkAndroidHardwareBufferUsageANDROID android_usage={.sType=VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_USAGE_ANDROID};
    if (type==EXT_AHB) {
        if (!shared_ahb_format(desc.format)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
        *usage|=VK_IMAGE_USAGE_SAMPLED_BIT;
        android_usage.pNext=caps.pNext;
        caps.pNext=&android_usage;
        needed=VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    }
#endif
    VkPhysicalDeviceExternalImageFormatInfo ext={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,.handleType=type};
    VkPhysicalDeviceImageFormatInfo2 query={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext=&ext,.type=VK_IMAGE_TYPE_2D,.tiling=VK_IMAGE_TILING_OPTIMAL,.format=desc.format,.usage=*usage};
    VkImageFormatProperties2 props={.sType=VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,.pNext=&caps};
    VkResult r=DRIVER(vkGetPhysicalDeviceImageFormatProperties2)(gpu,&query,&props);
    if (r) return r;
    if ((caps.externalMemoryProperties.externalMemoryFeatures&needed)!=needed ||
        !(caps.externalMemoryProperties.compatibleHandleTypes&type) ||
        !(props.imageFormatProperties.sampleCounts&VK_SAMPLE_COUNT_1_BIT)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if (yuv) {
        if (!conversion.combinedImageSamplerDescriptorCount) return VK_ERROR_FORMAT_NOT_SUPPORTED;
        if (conversion_count) *conversion_count=conversion.combinedImageSamplerDescriptorCount;
    }
#ifdef __ANDROID__
    if (type==EXT_AHB) {
        *native_usage=android_usage.androidHardwareBufferUsage | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
        if (*usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) *native_usage|=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
        if (yuv && conversion_count && !probe_ahb_yuv(gpu,desc,*native_usage)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
#endif
    *limits=props.imageFormatProperties;
    limits->maxMipLevels=limits->maxArrayLayers=1;
    limits->sampleCounts=VK_SAMPLE_COUNT_1_BIT;
    return VK_SUCCESS;
}
static VkResult make_shared_image(struct object *dev,struct ext_image_desc desc,VkImage *image,
                                  VkMemoryRequirements *req,struct native_lease *pending) {
    VkImageFormatProperties limits;
    VkImageUsageFlags usage;
    uint64_t native_usage;
    VkResult r=image_limits(dev->gpu,dev->external,desc,&limits,&usage,&native_usage,NULL);
    if (r) return r;
    if (!desc.width || !desc.height || desc.width>limits.maxExtent.width || desc.height>limits.maxExtent.height ||
        (shared_yuv(desc.format) && ((desc.width|desc.height)&1)))
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkDevice d=(VkDevice)dev->handle;
    VkExternalMemoryImageCreateInfo ext={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,.handleTypes=dev->external};
    VkImageCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.pNext=&ext,.imageType=VK_IMAGE_TYPE_2D,
        .format=desc.format,.extent={desc.width,desc.height,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,
        .tiling=VK_IMAGE_TILING_OPTIMAL,.usage=usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    r=DRIVER(vkCreateImage)(d,&ci,NULL,image);
    /* Failed creation leaves the output undefined. Only let the caller
     * destroy a valid image when the remaining allocation checks fail. */
    if (r) { *image=VK_NULL_HANDLE; return r; }
#ifdef __ANDROID__
    if (dev->external==EXT_AHB) {
        AHardwareBuffer_Desc a={.width=desc.width,.height=desc.height,.layers=1,
            .format=shared_ahb_format(desc.format),.usage=native_usage};
        if (AHardwareBuffer_allocate(&a,&pending->ahb)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        r=shared_ahb_req(d,pending->ahb,desc,req);
        return r==VK_ERROR_INVALID_EXTERNAL_HANDLE ? VK_ERROR_FORMAT_NOT_SUPPORTED : r;
    }
#else
    (void)pending;
#endif
    DRIVER(vkGetImageMemoryRequirements)(d,*image,req);
    return VK_SUCCESS;
}
static VkResult allocate_shared_image(struct object *dev,struct object *img,const struct ext_alloc *q,uint64_t *id) {
    if (!dev->external || img->owner!=q->device || !img->image_desc.width || q->importing>1 ||
        q->index>=VK_MAX_MEMORY_TYPES || !(img->image_req.memoryTypeBits & (1u<<q->index)) ||
        q->size!=img->image_req.size) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    VkDevice d=(VkDevice)dev->handle;
    VkMemoryDedicatedAllocateInfo ded={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.image=(VkImage)img->handle};
    VkExportMemoryAllocateInfo ex={.sType=VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,.pNext=&ded,.handleTypes=dev->external};
    VkMemoryAllocateInfo info={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&ex,
        .allocationSize=q->size,.memoryTypeIndex=q->index};
    struct native_lease l={.fd=-1};
    VkResult r=VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (q->importing) {
        struct lease_metadata expected=lease_meta(dev,q->size,q->index,true);
        expected.image=img->image_desc;
        if (!lease_exchange(&q->ticket,&l,false) || memcmp(&l.meta,&expected,sizeof(expected))) goto done;
    }
    VkImportMemoryFdInfoKHR fd={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,.pNext=&ded,.handleType=EXT_FD,.fd=l.fd};
    if (q->importing) info.pNext=&fd;
#ifdef __ANDROID__
    VkImportAndroidHardwareBufferInfoANDROID ahb={.sType=VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
        .pNext=&ded,.buffer=q->importing ? l.ahb : img->shared_ahb};
    if (dev->external==EXT_AHB) {
        VkMemoryRequirements req;
        if (!ahb.buffer || shared_ahb_req(d,ahb.buffer,img->image_desc,&req) || req.size!=q->size ||
            !(req.memoryTypeBits & (1u<<q->index))) goto done;
        info.pNext=&ahb;
    }
#endif
    VkDeviceMemory memory=VK_NULL_HANDLE;
    r=DRIVER(vkAllocateMemory)(d,&info,NULL,&memory);
    if (!r) {
        l.fd=-1;
        *id=store((uintptr_t)memory,T_VkDeviceMemory);
        struct object *mem=&table[*id];
        mem->allocation=q->size;
        mem->owner=q->device;
        mem->external=q->importing ? 0 : dev->external;
        mem->external_index=q->index;
        mem->external_dedicated=true;
        mem->image_desc=img->image_desc;
#ifdef __ANDROID__
        if (img->shared_ahb) {
            if (q->importing) AHardwareBuffer_release(img->shared_ahb);
            else mem->shared_ahb=img->shared_ahb;
            img->shared_ahb=NULL;
        }
#endif
    }
done:
    lease_close(&l);
    return r;
}
static void shared_image_dispatch(uint32_t op) {
    if (!copy_aware || !interop_api) fail();
    uint64_t id;
    VkResult r;
    if (op==EXT_IMAGE_ALLOC) {
        struct ext_alloc q;
        input(&q,sizeof(q)); check_end();
        struct object *dev=lookup(q.device,T_VkDevice);
        r=allocate_shared_image(dev,lookup(q.buffer,T_VkImage),&q,&id);
        output(&r,sizeof(r));
        if (!r) output(&id,sizeof(id));
        return;
    }
    struct ext_image_desc desc;
    input(&id,sizeof(id)); input(&desc,sizeof(desc)); check_end();
    if (op==EXT_IMAGE_CAPS) {
        VkPhysicalDevice gpu=(VkPhysicalDevice)lookup(id,T_VkPhysicalDevice)->handle;
        VkImageFormatProperties limits;
        VkImageUsageFlags usage;
        uint64_t native_usage;
        uint32_t count=0;
        r=image_limits(gpu,external_driver(gpu),desc,&limits,&usage,&native_usage,&count);
        output(&r,sizeof(r));
        if (!r) output(&limits,sizeof(limits));
        /* Old clients set both dimensions to zero for format queries. */
        if (!r && desc.width==1 && !desc.height && shared_yuv(desc.format)) output(&count,sizeof(count));
        return;
    }
    struct object *dev=lookup(id,T_VkDevice);
    VkImage image=VK_NULL_HANDLE;
    VkMemoryRequirements req={0};
    struct native_lease pending={.fd=-1};
    r=make_shared_image(dev,desc,&image,&req,&pending);
    output(&r,sizeof(r));
    if (!r) output(&req,sizeof(req));
    if (!r && op==EXT_IMAGE_CREATE) {
        uint64_t handle=store((uintptr_t)image,T_VkImage);
        struct object *img=&table[handle];
        img->format=desc.format;
        img->owner=id;
        img->image_desc=desc;
        img->image_req=req;
#ifdef __ANDROID__
        img->shared_ahb=pending.ahb;
        pending.ahb=NULL;
#endif
        output(&handle,sizeof(handle));
    } else if (image) DRIVER(vkDestroyImage)((VkDevice)dev->handle,image,NULL);
    lease_close(&pending);
}
