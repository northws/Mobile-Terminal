/* AHB-backed hosts must not query requirements of unbound external images.
 * Cache the dedicated allocation contract under the same lock as image IDs. */
static VkMemoryRequirements shared_reqs[MAX_OBJECTS];
static void fill_chain(void *chain, const void *value, size_t bytes);
static bool shared_yuv(VkFormat f) {
    return f==VK_FORMAT_G8_B8R8_2PLANE_420_UNORM || f==VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM ||
           f==VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16;
}
/* Turnip 26.3.2 can lose the boundary cache line when one unaligned
 * image-to-buffer command mixes Y8 (3D) and CbCr (2D) regions. Record
 * independent copies so each uses its own unaligned store bookkeeping.
 * Preserve the caller's buffer offsets, row pitches and command order. */
static bool split_plane_readback(uint32_t count,VkImageAspectFlags first) {
    return count>1 && (first & (VK_IMAGE_ASPECT_PLANE_0_BIT|VK_IMAGE_ASPECT_PLANE_1_BIT|VK_IMAGE_ASPECT_PLANE_2_BIT));
}
static VkExternalMemoryHandleTypeFlags shared_image_types(const VkImageCreateInfo *ci) {
    const VkExternalMemoryImageCreateInfo *ext=find_next(ci->pNext,VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
    return ext ? ext->handleTypes : 0;
}
static void shared_dedicated(void *chain) {
    VkMemoryDedicatedRequirements ded={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
        .prefersDedicatedAllocation=VK_TRUE,.requiresDedicatedAllocation=VK_TRUE};
    fill_chain(chain,&ded,sizeof(ded));
}
static bool shared_requirements(uintptr_t id,VkMemoryRequirements *req,void *chain) {
    if (id>=MAX_OBJECTS || !shared_reqs[id].size) return false;
    *req=shared_reqs[id];
    shared_dedicated(chain);
    return true;
}
static VkResult shared_image_caps(VkPhysicalDevice gpu,const VkPhysicalDeviceImageFormatInfo2 *info,
        const VkPhysicalDeviceExternalImageFormatInfo *ext,VkImageFormatProperties2 *props) {
    VkExternalImageFormatProperties out={.sType=VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    fill_chain(props->pNext,&out,sizeof(out));
    if (!interop_api || !external_api || ext->handleType!=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT ||
        ext->pNext || info->type!=VK_IMAGE_TYPE_2D || info->tiling!=VK_IMAGE_TILING_OPTIMAL || info->flags)
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    /* CAPS has no dimensions. Request one extra descriptor-count word in
     * that operation only. Older hosts return just the image limits. */
    bool yuv=shared_yuv(info->format);
    struct ext_image_desc desc={.format=info->format,.usage=info->usage,.width=yuv};
    VkSamplerYcbcrConversionImageFormatProperties conversion={
        .sType=VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_IMAGE_FORMAT_PROPERTIES};
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    send_object((uintptr_t)gpu,true);
    input(&desc,sizeof(desc));
    call_host(EXT_IMAGE_CAPS);
    VkResult result;
    output(&result,sizeof(result));
    if (!result) {
        output(&props->imageFormatProperties,sizeof(props->imageFormatProperties));
        if (yuv) {
            if (incoming.pos<incoming.len) output(&conversion.combinedImageSamplerDescriptorCount,sizeof(uint32_t));
            fill_chain(props->pNext,&conversion,sizeof(conversion));
            if (!conversion.combinedImageSamplerDescriptorCount) {
                props->imageFormatProperties=(VkImageFormatProperties){0};
                result=VK_ERROR_FORMAT_NOT_SUPPORTED;
            }
        }
    }
    if (!result) {
        out.externalMemoryProperties=(VkExternalMemoryProperties){
            .compatibleHandleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
            .externalMemoryFeatures=VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT |
                VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT};
        fill_chain(props->pNext,&out,sizeof(out));
    }
    end_call();
    return result;
}
static VkResult create_shared_image(VkDevice d,const VkImageCreateInfo *ci,VkImage *image,VkMemoryRequirements2 *req) {
    if (req) req->memoryRequirements=(VkMemoryRequirements){0};
    if (!interop_api || !can_share(d) || shared_image_types(ci)!=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    if (((const VkBaseInStructure *)ci->pNext)->pNext || ci->flags || ci->imageType!=VK_IMAGE_TYPE_2D ||
        ci->tiling!=VK_IMAGE_TILING_OPTIMAL || ci->initialLayout!=VK_IMAGE_LAYOUT_UNDEFINED ||
        ci->sharingMode!=VK_SHARING_MODE_EXCLUSIVE || ci->samples!=VK_SAMPLE_COUNT_1_BIT ||
        ci->mipLevels!=1 || ci->arrayLayers!=1 || ci->extent.depth!=1 ||
        (shared_yuv(ci->format) && ((ci->extent.width|ci->extent.height)&1))) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    struct ext_image_desc desc={ci->format,ci->extent.width,ci->extent.height,ci->usage};
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    send_object((uintptr_t)d,true);
    input(&desc,sizeof(desc));
    call_host(image ? EXT_IMAGE_CREATE : EXT_IMAGE_REQUIREMENTS);
    VkResult result;
    output(&result,sizeof(result));
    if (!result) {
        VkMemoryRequirements requirements;
        output(&requirements,sizeof(requirements));
        if (image) {
            output_objects(image,1,T_VkImage,false);
            image_formats[(uintptr_t)*image]=ci->format;
            shared_reqs[(uintptr_t)*image]=requirements;
        } else {
            req->memoryRequirements=requirements;
            shared_dedicated(req->pNext);
        }
    }
    end_call();
    return result;
}
