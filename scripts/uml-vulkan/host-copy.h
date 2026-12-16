/* Pack the actual texel rows of a host-image transfer. The CPU pointer and
 * row/slice padding belong to the guest. Recompute the transfer length on
 * Android from the format recorded when the corresponding image was created. */
struct texel_block { unsigned x, y, z, bytes; };
static struct texel_block block_info(VkFormat format, VkImageAspectFlags aspect) {
    switch (format) {
#include "formats.inc"
    default: return (struct texel_block){0};
    }
}
struct copy_region {
    VkImageSubresourceLayers layers;
    VkOffset3D offset;
    VkExtent3D extent;
};
struct copy_request { uint64_t device, image; VkImageLayout layout; uint32_t count; };
struct packed_rows { size_t bytes, rows, slices, total; };
static bool copy_size(struct copy_region r, struct texel_block b, struct packed_rows *p) {
    if (!b.bytes || !r.extent.width || !r.extent.height || !r.extent.depth || !r.layers.layerCount) return false;
    p->bytes = (1ul+(r.extent.width-1)/b.x)*b.bytes;
    p->rows = 1ul+(r.extent.height-1)/b.y;
    p->slices = (1ul+(r.extent.depth-1)/b.z)*r.layers.layerCount;
    if (p->bytes > MAX_PACKET/p->rows || p->slices > MAX_PACKET/(p->bytes*p->rows)) return false;
    p->total = p->bytes*p->rows*p->slices;
    return true;
}
#ifdef UML_COPY_SERVER
static void output_image(VkImage image, VkFormat format) {
    uintptr_t id = store((uintptr_t)image, T_VkImage);
    if (id) table[id].format = format;
    output(&id, sizeof(id));
}
static void image_transfer(uint32_t op) {
    if (active_api != VK_API_VERSION_1_4) fail();
    if (op == COPY_CAPS) { check_end(); copy_aware = true; return; }
    if (!copy_aware) fail();
    if (op == COPY_FORMAT) {
        uint64_t id;
        VkFormat fmt;
        input(&id, 8);
        input(&fmt, sizeof(fmt));
        check_end();
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(id, T_VkPhysicalDevice)->handle;
        VkFormatProperties3 f = {.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 p = {.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,.pNext=&f};
        DRIVER(vkGetPhysicalDeviceFormatProperties2)(gpu, fmt, &p);
        output(&p.formatProperties, sizeof(p.formatProperties));
        output(&f, sizeof(f));
        return;
    }
    struct copy_request q;
    input(&q, sizeof(q));
    VkDevice device = (VkDevice)lookup(q.device, T_VkDevice)->handle;
    struct object *obj = lookup(q.image, T_VkImage);
    VkImage image = (VkImage)obj->handle;
    if (!q.count || q.count > 4096) fail();
    bool upload = op == COPY_FROM_HOST;
    VkMemoryToImageCopy *src = upload ? alloc_zero(q.count*sizeof(*src)) : NULL;
    VkImageToMemoryCopy *dst = upload ? NULL : alloc_zero(q.count*sizeof(*dst));
    size_t *lengths = alloc_zero(q.count*sizeof(*lengths));
    for (uint32_t i=0; i<q.count; ++i) {
        struct copy_region r;
        input(&r, sizeof(r));
        struct packed_rows p;
        if (!copy_size(r, block_info(obj->format, r.layers.aspectMask), &p)) fail();
        lengths[i] = p.total;
        if (upload) src[i] = (VkMemoryToImageCopy){.sType=VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY,
            .pHostPointer=pull(p.total), .imageSubresource=r.layers, .imageOffset=r.offset, .imageExtent=r.extent};
        else dst[i] = (VkImageToMemoryCopy){.sType=VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY,
            .pHostPointer=alloc_zero(p.total), .imageSubresource=r.layers, .imageOffset=r.offset, .imageExtent=r.extent};
    }
    check_end();
    VkResult status = upload ? MODERN(vkCopyMemoryToImage)(device, &(VkCopyMemoryToImageInfo){
        .sType=VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO, .dstImage=image, .dstImageLayout=q.layout,
        .regionCount=q.count, .pRegions=src}) : MODERN(vkCopyImageToMemory)(device, &(VkCopyImageToMemoryInfo){
        .sType=VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO, .srcImage=image, .srcImageLayout=q.layout,
        .regionCount=q.count, .pRegions=dst});
    output(&status, sizeof(status));
    if (!status && !upload) for (uint32_t i=0; i<q.count; ++i) output(dst[i].pHostPointer, lengths[i]);
}
#else
static VkFormat image_formats[MAX_OBJECTS];
static VkResult transfer_rows(VkDevice device, VkImage image, VkImageLayout layout, uint32_t n,
        const VkMemoryToImageCopy *src, const VkImageToMemoryCopy *dst) {
    uintptr_t id = (uintptr_t)image;
    if (!id || id >= MAX_OBJECTS || !n || n > 4096) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct copy_request q = {object_id((uintptr_t)device, true), id, layout, n};
    size_t budget = MAX_PACKET - sizeof(q);
    input(&q,sizeof(q));
    VkResult status = VK_SUCCESS;
    /* Validate every region before calling the driver. For downloads, replay
     * the same pitches only after the whole operation has succeeded. */
    for (int pass=0; pass<2; ++pass) {
        for (uint32_t i=0; i<n; ++i) {
            struct copy_region r;
            uint32_t row, height;
            uint8_t *ptr;
            if (src) {
                r = (struct copy_region){src[i].imageSubresource, src[i].imageOffset, src[i].imageExtent};
                row = src[i].memoryRowLength; height = src[i].memoryImageHeight;
                ptr = (uint8_t *)src[i].pHostPointer;
            } else {
                r = (struct copy_region){dst[i].imageSubresource, dst[i].imageOffset, dst[i].imageExtent};
                row = dst[i].memoryRowLength; height = dst[i].memoryImageHeight;
                ptr = dst[i].pHostPointer;
            }
            struct texel_block b = block_info(image_formats[id], r.layers.aspectMask);
            struct packed_rows p;
            if (!ptr || !copy_size(r,b,&p) || (row && (row < r.extent.width || row%b.x)) ||
                (height && (height < r.extent.height || height%b.y))) goto unsupported;
            size_t pitch = row ? (size_t)(row/b.x)*b.bytes : p.bytes;
            size_t slice, span;
            if (__builtin_mul_overflow(pitch, height ? height/b.y : p.rows, &slice) ||
                __builtin_mul_overflow(slice, p.slices, &span) || span > UINTPTR_MAX-(uintptr_t)ptr) goto unsupported;
            if (!pass) {
                size_t charge = sizeof(VkImageToMemoryCopy)+sizeof(size_t)+p.total+16;
                if (charge > budget) { status = VK_ERROR_OUT_OF_HOST_MEMORY; goto abort_copy; }
                budget -= charge;
                input(&r, sizeof(r));
                if (dst) continue;
            }
            uint8_t *packed;
            if (src) {
                uint32_t pos = (outgoing.len+7u)&~7u;
                if (p.total > MAX_PACKET-pos) fail();
                memset(outgoing.data+outgoing.len, 0, pos-outgoing.len);
                packed = outgoing.data+pos;
                outgoing.len = pos+p.total;
            } else packed = pull(p.total);
            for (size_t z=0; z<p.slices; ++z) for (size_t y=0; y<p.rows; ++y) {
                uint8_t *line = ptr + z*slice + y*pitch;
                if (src) memcpy(packed,line,p.bytes);
                else memcpy(line,packed,p.bytes);
                packed += p.bytes;
            }
        }
        if (pass) break;
        call_host(src ? COPY_FROM_HOST : COPY_TO_HOST);
        output(&status,sizeof(status));
        if (src || status) break;
    }
    end_call();
    return status;
unsupported:
    status = VK_ERROR_FORMAT_NOT_SUPPORTED;
abort_copy:
    outgoing.len = 0;
    end_call();
    return status;
}
static VkResult wrap_vkCopyMemoryToImage(VkDevice d, const VkCopyMemoryToImageInfo *info) {
    if (info->flags) return VK_ERROR_FEATURE_NOT_PRESENT;
    return transfer_rows(d,info->dstImage,info->dstImageLayout,info->regionCount,info->pRegions,NULL);
}
static VkResult wrap_vkCopyImageToMemory(VkDevice d, const VkCopyImageToMemoryInfo *info) {
    if (info->flags) return VK_ERROR_FEATURE_NOT_PRESENT;
    return transfer_rows(d,info->srcImage,info->srcImageLayout,info->regionCount,NULL,info->pRegions);
}
#endif
