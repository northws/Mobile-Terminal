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
static bool copy_size(struct copy_region r, struct texel_block b, size_t limit, struct packed_rows *p) {
    if (!b.bytes || !r.extent.width || !r.extent.height || !r.extent.depth || !r.layers.layerCount) return false;
    p->bytes = (1ul+(r.extent.width-1)/b.x)*b.bytes;
    p->rows = 1ul+(r.extent.height-1)/b.y;
    p->slices = (1ul+(r.extent.depth-1)/b.z)*r.layers.layerCount;
    if (p->bytes > limit/p->rows || p->slices > limit/(p->bytes*p->rows)) return false;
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
    if (op == COPY_CAPS) {
        if (incoming.len) {
            uint32_t caps;
            input(&caps,4);
            if ((caps & ~(UML_RESOLVE_API | UML_INTEROP_API | UML_DESKTOP_API | UML_MAINT2_API)) != UML_SHADER_API) fail();
            desktop_api = (caps & UML_DESKTOP_API) != 0;
            maintenance2_api = desktop_api && (caps & UML_MAINT2_API) != 0;
            interop_api = (caps & UML_INTEROP_API) != 0;
            resolve_aware = (caps & UML_RESOLVE_API) != 0;
            shader_aware = true;
        }
        check_end();
        copy_aware = true;
        return;
    }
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
    VkResult *reply = reserve_payload(sizeof(VkResult));
    for (uint32_t i=0; i<q.count; ++i) {
        struct copy_region r;
        input(&r, sizeof(r));
        struct packed_rows p;
        if (!copy_size(r, block_info(obj->format, r.layers.aspectMask), MAX_PACKET, &p)) fail();
        if (upload) src[i] = (VkMemoryToImageCopy){.sType=VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY,
            .pHostPointer=pull(p.total), .imageSubresource=r.layers, .imageOffset=r.offset, .imageExtent=r.extent};
        else dst[i] = (VkImageToMemoryCopy){.sType=VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY,
            .pHostPointer=reserve_payload(p.total), .imageSubresource=r.layers, .imageOffset=r.offset, .imageExtent=r.extent};
    }
    check_end();
    VkResult status = upload ? MODERN(vkCopyMemoryToImage)(device, &(VkCopyMemoryToImageInfo){
        .sType=VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO, .dstImage=image, .dstImageLayout=q.layout,
        .regionCount=q.count, .pRegions=src}) : MODERN(vkCopyImageToMemory)(device, &(VkCopyImageToMemoryInfo){
        .sType=VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO, .srcImage=image, .srcImageLayout=q.layout,
        .regionCount=q.count, .pRegions=dst});
    *reply = status;
    if (status) outgoing.len = sizeof(status);
}
#else
static VkFormat image_formats[MAX_OBJECTS];
struct row_plan {
    struct copy_region region;
    struct texel_block block;
    struct packed_rows packed;
    uint8_t *ptr;
    size_t pitch, slice;
};
/* Keep room for aligned region metadata and the server's scratch arrays.
 * No transient allocation is proportional to image size. */
#define COPY_BATCH 64u
#define COPY_PAYLOAD (MAX_PACKET - COPY_BATCH * 256u)
static bool plan_rows(VkFormat format, const VkMemoryToImageCopy *src, const VkImageToMemoryCopy *dst,
                      uint32_t i, struct row_plan *v) {
    uint32_t row, height;
    if (src) {
        v->region = (struct copy_region){src[i].imageSubresource,src[i].imageOffset,src[i].imageExtent};
        row = src[i].memoryRowLength; height = src[i].memoryImageHeight;
        v->ptr = (uint8_t *)src[i].pHostPointer;
    } else {
        v->region = (struct copy_region){dst[i].imageSubresource,dst[i].imageOffset,dst[i].imageExtent};
        row = dst[i].memoryRowLength; height = dst[i].memoryImageHeight;
        v->ptr = dst[i].pHostPointer;
    }
    struct copy_region r = v->region;
    struct texel_block b = v->block = block_info(format, r.layers.aspectMask);
    if (!v->ptr || !copy_size(r,b,SIZE_MAX,&v->packed) || v->packed.bytes > COPY_PAYLOAD ||
        (row && (row < r.extent.width || row%b.x)) || (height && (height < r.extent.height || height%b.y)) ||
        r.offset.y < 0 || r.offset.z < 0 || r.extent.height-1 > (uint32_t)(INT32_MAX-r.offset.y) ||
        r.extent.depth-1 > (uint32_t)(INT32_MAX-r.offset.z) ||
        r.layers.layerCount-1 > UINT32_MAX-r.layers.baseArrayLayer) return false;
    v->pitch = row ? (size_t)(row/b.x)*b.bytes : v->packed.bytes;
    size_t span;
    return !__builtin_mul_overflow(v->pitch,height ? height/b.y : v->packed.rows,&v->slice) &&
           !__builtin_mul_overflow(v->slice,v->packed.slices,&span) && span <= UINTPTR_MAX-(uintptr_t)v->ptr;
}
static void copy_lines(const struct row_plan *v, bool upload) {
    uint8_t *packed;
    struct packed_rows p = v->packed;
    if (upload) {
        uint32_t pos = (outgoing.len+7u)&~7u;
        if (p.total > MAX_PACKET-pos) fail();
        memset(outgoing.data+outgoing.len, 0, pos-outgoing.len);
        packed = outgoing.data+pos;
        outgoing.len = pos+p.total;
    } else packed = pull(p.total);
    if (v->pitch == p.bytes && v->slice == p.rows * p.bytes) {
        if (upload) memcpy(packed, v->ptr, p.total);
        else memcpy(v->ptr, packed, p.total);
        return;
    }
    for (size_t z=0; z<p.slices; ++z) for (size_t y=0; y<p.rows; ++y) {
        uint8_t *line = v->ptr + z*v->slice + y*v->pitch;
        if (upload) memcpy(packed,line,p.bytes);
        else memcpy(line,packed,p.bytes);
        packed += p.bytes;
    }
}
static VkResult send_rows(struct copy_request q, const struct row_plan *plans, bool upload) {
    input(&q,sizeof(q));
    for (uint32_t i=0; i<q.count; ++i) {
        input(&plans[i].region,sizeof(plans[i].region));
        if (upload) copy_lines(&plans[i],true);
    }
    call_host(upload ? COPY_FROM_HOST : COPY_TO_HOST);
    VkResult status;
    output(&status,sizeof(status));
    if (!status && !upload) for (uint32_t i=0; i<q.count; ++i) copy_lines(&plans[i],false);
    check_end();
    return status;
}
/* Split at texel-block boundaries. Keep a partial block only at the end
 * of its original extent, even for array layers and compressed 3D images. */
static VkResult split_rows(struct copy_request q, const struct row_plan *v, bool upload) {
    const struct texel_block b = v->block;
    const size_t depth = v->packed.slices / v->region.layers.layerCount;
    const size_t step = COPY_PAYLOAD / v->packed.bytes;
    q.count = 1;
    const size_t batch = step >= v->packed.rows ? step / v->packed.rows : 1;
    for (size_t z=0; z<v->packed.slices;) {
        size_t count = depth == 1 ? v->packed.slices - z : depth - z % depth;
        if (count > batch) count = batch;
        for (size_t y=0; y<v->packed.rows; y+=step) {
            struct row_plan tile = *v;
            struct copy_region *r = &tile.region;
            r->layers.baseArrayLayer += z/depth;
            r->layers.layerCount = depth == 1 ? count : 1;
            r->offset.z += (z%depth)*b.z;
            r->offset.y += y*b.y;
            r->extent.depth -= (z%depth)*b.z;
            r->extent.height -= y*b.y;
            if (depth > 1 && r->extent.depth > count*b.z) r->extent.depth = count*b.z;
            if (r->extent.height > step*b.y) r->extent.height = step*b.y;
            tile.ptr += z*v->slice + y*v->pitch;
            if (!copy_size(*r,b,COPY_PAYLOAD,&tile.packed)) fail();
            VkResult status = send_rows(q,&tile,upload);
            if (status) return status;
        }
        z += count;
    }
    return VK_SUCCESS;
}
static VkResult transfer_rows(VkDevice device, VkImage image, VkImageLayout layout, uint32_t n,
        const VkMemoryToImageCopy *src, const VkImageToMemoryCopy *dst) {
    uintptr_t id = (uintptr_t)image;
    if (!id || id >= MAX_OBJECTS || !n || n > 4096 || (!src && !dst)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct copy_request q = {object_id((uintptr_t)device,true),id,layout,0};
    struct row_plan plans[COPY_BATCH], v;
    VkResult status = VK_SUCCESS;
    size_t left = COPY_PAYLOAD;
    /* Check the entire request before issuing the first partial transfer. */
    for (uint32_t i=0; i<n; ++i) if (!plan_rows(image_formats[id],src,dst,i,&v)) {
        end_call();
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
    for (uint32_t i=0; i<n; ++i) {
        if (!plan_rows(image_formats[id],src,dst,i,&v)) fail();
        if (q.count && (q.count==COPY_BATCH || v.packed.total>left)) {
            status = send_rows(q,plans,src != NULL);
            if (status) break;
            q.count = 0;
            left = COPY_PAYLOAD;
        }
        if (v.packed.total>left) {
            status = split_rows(q,&v,src != NULL);
            if (status) break;
        } else {
            plans[q.count++] = v;
            left -= v.packed.total;
        }
    }
    if (!status && q.count) status = send_rows(q,plans,src != NULL);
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
