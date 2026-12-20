#pragma once
#include "protocol.h"
#include "objects.inc"
#include <vulkan/vulkan.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
_Static_assert(sizeof(void *) == 8 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "LP64 LE only");
static _Noreturn void fail(void);
static int stream = -1;
/* The optional CreateDevice trailer carries only feature bits. Rebuild
 * the chain locally so neither pointers nor caller-owned padding cross. */
struct shader_features {
    VkPhysicalDevice16BitStorageFeatures storage;
    VkPhysicalDeviceVariablePointersFeatures pointers;
};
static inline struct shader_features shader_chain(void) {
    return (struct shader_features){
        .storage.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES,
        .pointers.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES};
}
enum { FORMAT_LIST = 1u << 11, PROVOKING = 1u << 12, LAST_VERTEX = 1u << 13, XFB_PRESERVE = 1u << 14 };
/* Device extension/feature word, independent of the API version handshake. */
enum { UML_NESTED_EXT = 1u << 19, UML_NESTED = 1u << 20, UML_NESTED_RENDER = 1u << 21,
       UML_NESTED_SIMULTANEOUS = 1u << 22, UML_INLINE_EXT = 1u << 23, UML_UNUSED_EXT = 1u << 24,
       UML_UNUSED_FEATURE = 1u << 25, UML_VIEWPORT_EXT = 1u << 26, UML_EXT_FENCE = 1u << 27, QUERY_NESTED = 8 };
#define STENCIL_DESCRIPTION UINT32_MAX
#define STENCIL_INPUT (UINT32_MAX-1u)
#define STENCIL_DEPTH (UINT32_MAX-2u)
#define STENCIL_RESOLVE (UINT32_MAX-3u)
#define UML_NESTED_FEATURES (UML_NESTED | UML_NESTED_RENDER | UML_NESTED_SIMULTANEOUS)
struct nested_info {
    VkPhysicalDeviceNestedCommandBufferFeaturesEXT features;
    VkPhysicalDeviceNestedCommandBufferPropertiesEXT props;
    VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT unused;
};
struct provoking_info {
    VkPhysicalDeviceProvokingVertexFeaturesEXT features;
    VkPhysicalDeviceProvokingVertexPropertiesEXT props;
};
struct features_11 {
    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr;
    VkPhysicalDeviceShaderDrawParametersFeatures draw;
    VkPhysicalDeviceMultiviewFeatures views;
};
struct properties_11 {
    VkPhysicalDeviceMultiviewProperties views;
    VkPhysicalDevicePointClippingProperties clipping;
};
static size_t checked_size(size_t n, size_t unit) {
    if (n > MAX_PACKET / unit) fail();
    return n * unit;
}
static void send_packet(void *prefix, size_t count, void *header, size_t size, void *data, size_t bytes) {
    struct iovec vectors[] = {{prefix,count},{header,size},{data,bytes}};
    struct msghdr msg = {.msg_iov=vectors + !count, .msg_iovlen=1 + !!count + !!bytes};
    while (msg.msg_iovlen) {
        ssize_t n = sendmsg(stream, &msg, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail();
        size_t rest = n;
        while (msg.msg_iovlen && rest >= msg.msg_iov->iov_len) {
            rest -= msg.msg_iov->iov_len;
            ++msg.msg_iov;
            --msg.msg_iovlen;
        }
        if (rest) {
            msg.msg_iov->iov_base = (char *)msg.msg_iov->iov_base + rest;
            msg.msg_iov->iov_len -= rest;
        }
    }
}
#ifdef UML_SERVER_READAHEAD
static struct { uint8_t data[65536]; size_t pos, end; } buffered;
#endif
static void transfer(void *ptr, size_t bytes, bool sending) {
    char *p = ptr;
    while (bytes) {
#ifdef UML_SERVER_READAHEAD
        if (!sending && (buffered.pos < buffered.end || bytes < sizeof(buffered.data))) {
            if (buffered.pos == buffered.end) {
                ssize_t got = recv(stream, buffered.data, sizeof(buffered.data), 0);
                if (got < 0 && errno == EINTR) continue;
                if (got <= 0) fail();
                buffered.pos = 0;
                buffered.end = got;
            }
            size_t copy = buffered.end - buffered.pos;
            if (copy > bytes) copy = bytes;
            memcpy(p, buffered.data + buffered.pos, copy);
            buffered.pos += copy;
            p += copy;
            bytes -= copy;
            continue;
        }
#endif
        ssize_t n = sending ? send(stream, p, bytes, MSG_NOSIGNAL) : recv(stream, p, bytes, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail();
        p += n;
        bytes -= n;
    }
}
/* Fixed storage keeps the nested structures stable while following pointers.
 * Only the portion actually used is faulted in. Never send stale padding. */
struct packet { _Alignas(8) uint8_t data[MAX_PACKET]; uint32_t len, pos; };
static struct packet incoming, outgoing;
static void *reserve_payload(size_t n) {
    uint32_t pos = outgoing.len, aligned = (pos + 7u) & ~7u;
    if (n > MAX_PACKET - aligned) fail();
    memset(outgoing.data + pos, 0, aligned - pos);
    outgoing.len = aligned + n;
    return outgoing.data + aligned;
}
static void *push(const void *p, size_t n) {
    return memcpy(reserve_payload(n), p, n);
}
static void *pull(size_t n) {
    uint32_t aligned = (incoming.pos + 7u) & ~7u;
    if (aligned > incoming.len || n > incoming.len - aligned) fail();
    incoming.pos = aligned + n;
    return incoming.data + aligned;
}
static void check_end(void) { if (incoming.pos != incoming.len) fail(); }
static void receive_packet(void) {
    transfer(&incoming.len, sizeof(incoming.len), false);
    if (incoming.len > MAX_PACKET) fail();
    incoming.pos = 0;
    transfer(incoming.data, incoming.len, false);
}

/* Explicit non-coherent operations transfer exactly the requested atoms.
 * A comparison with the old snapshot cannot distinguish a rewrite from no write. */
static inline void get_range(uint8_t *dst, uint8_t *last, uint32_t size) {
    if (!size || size > UML_MAP_CHUNK) fail();
    const void *data = pull(size);
    check_end();
    memcpy(dst, data, size);
    memcpy(last, data, size);
}

#if defined(__aarch64__)
#include <arm_neon.h>
#endif
static inline bool equal_block(const uint8_t *src, const uint8_t *last) {
#if defined(__aarch64__)
    uint8x16_t diff = veorq_u8(vld1q_u8(src), vld1q_u8(last));
    for (unsigned offset = 16; offset < 64; offset += 16)
        diff = vorrq_u8(diff, veorq_u8(vld1q_u8(src + offset), vld1q_u8(last + offset)));
    return vmaxvq_u8(diff) == 0;
#else
    return memcmp(src, last, 64) == 0;
#endif
}

/* At most one ordered record per dirty page. Trim unchanged 64-byte
 * blocks from each end when supported. Dense pages still cost exactly
 * eight bytes of metadata. Offsets are relative to the requested range. */
struct map_span { uint32_t start, bytes; };
struct map_profile { uint64_t pages, changed, span, gaps; };
static inline bool put_profiled(const uint8_t *src, uint8_t *last, uint32_t size, bool compact,
                                struct map_profile *profile) {
    if (!size || size > UML_MAP_CHUNK) fail();
    uint32_t before = outgoing.len;
    for (uint32_t pos = 0; pos < size; pos += UML_MAP_PAGE) {
        uint32_t n = size - pos < UML_MAP_PAGE ? size - pos : UML_MAP_PAGE;
        uint32_t start = pos;
        if (compact) {
            while (n >= 64 && equal_block(src + start, last + start)) { start += 64; n -= 64; }
            if (!n || (n < 64 && !memcmp(src + start, last + start, n))) continue;
            while (n > 64 && equal_block(src + start + n - 64, last + start + n - 64)) n -= 64;
            push(&(struct map_span){start,n}, sizeof(struct map_span));
        } else {
            if (!memcmp(src + pos, last + pos, n)) continue;
            push(&pos, sizeof(pos));
        }
        // Opt-in diagnostics only. A second page scan is never on the normal path.
        if (profile) {
            uint32_t changed = 0;
            for (uint32_t i = start; i < start+n; ++i) changed += src[i] != last[i];
            profile->pages++;
            profile->changed += changed;
            profile->span += n;
            if (n >= 256 && !memcmp(src+start+n/2-64, last+start+n/2-64, 128)) profile->gaps++;
        }
        const void *sent = push(src + start, n);
        memcpy(last + start, sent, n);
    }
    return outgoing.len != before;
}
static inline bool put_changes(const uint8_t *src, uint8_t *last, uint32_t size, bool compact) {
    return put_profiled(src, last, size, compact, NULL);
}
static void get_changes(uint8_t *dst, uint8_t *last, uint32_t size, bool compact) {
    if (!size || size > UML_MAP_CHUNK) fail();
    uint32_t next_page = 0;
    while (incoming.pos < incoming.len) {
        struct map_span span = {0};
        size_t header = compact ? sizeof(span) : sizeof(span.start);
        memcpy(&span, pull(header), header);
        uint32_t pos = span.start;
        if (pos < next_page || pos >= size || pos % (compact ? 64 : UML_MAP_PAGE)) fail();
        next_page = pos - pos % UML_MAP_PAGE + UML_MAP_PAGE;
        uint32_t limit = (size < next_page ? size : next_page) - pos;
        uint32_t n = compact ? span.bytes : limit;
        if (!n || n > limit || (limit - n) % 64) fail();
        const uint8_t *src = pull(n);
        /* Preserve pending writes on this side even within a dirty page. */
        if (!memcmp(dst + pos, last + pos, n)) memcpy(dst + pos, src, n);
        else for (uint32_t i = 0; i < n; ++i)
            if (src[i] != last[pos+i] && dst[pos+i] == last[pos+i]) dst[pos+i] = src[i];
        memcpy(last + pos, src, n);
    }
}

/* Negotiated desktop GL support. No application or driver pointers on the wire. */
enum { QUERY_DESKTOP = 9, GL_XFB=1, GL_COND=2, GL_CLIP=4, GL_BORDER=8,
       GL_DIVISOR=16, GL_LINES=32, GL_STREAMS=64, GL_MIRROR=128, GL_INDIRECT=256 };
struct desktop_caps {
    uint32_t extensions;
    VkPhysicalDeviceTransformFeedbackFeaturesEXT xfb;
    VkPhysicalDeviceTransformFeedbackPropertiesEXT limits;
    VkPhysicalDeviceConditionalRenderingFeaturesEXT conditional;
    VkPhysicalDeviceDepthClipEnableFeaturesEXT clip;
    VkPhysicalDeviceCustomBorderColorFeaturesEXT border;
    VkPhysicalDeviceCustomBorderColorPropertiesEXT colors;
    VkPhysicalDeviceVertexAttributeDivisorPropertiesEXT divisor;
};
struct desktop_request {
    uint32_t extensions;
    VkBool32 feedback, conditional, clip, border, untyped;
};
/* Explicit 1.4 profile. No host CPU pointers or exportable memory handles. */
struct feature14 {
    VkPhysicalDeviceVulkan12Features v12;
    VkPhysicalDeviceVulkan13Features v13;
    VkPhysicalDeviceVulkan14Features v14;
};
struct property14 {
    VkPhysicalDeviceVulkan12Properties v12;
    VkPhysicalDeviceVulkan13Properties v13;
    VkPhysicalDeviceVulkan14Properties v14;
};
static inline struct feature14 empty_features14(void) {
    return (struct feature14){
        .v12.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .v13.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .v14.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES};
}
/* GPU addresses additionally require the hardware check on the server. */
static inline struct feature14 filter_features14(const struct feature14 *f) {
    struct feature14 out = empty_features14();
#define KEEP(field) out.field = !!f->field
    KEEP(v12.bufferDeviceAddress);
    KEEP(v12.bufferDeviceAddressCaptureReplay);
    KEEP(v12.descriptorIndexing);
    KEEP(v12.shaderInputAttachmentArrayDynamicIndexing);
    KEEP(v12.shaderUniformTexelBufferArrayDynamicIndexing);
    KEEP(v12.shaderStorageTexelBufferArrayDynamicIndexing);
    KEEP(v12.shaderUniformBufferArrayNonUniformIndexing);
    KEEP(v12.shaderSampledImageArrayNonUniformIndexing);
    KEEP(v12.shaderStorageBufferArrayNonUniformIndexing);
    KEEP(v12.shaderStorageImageArrayNonUniformIndexing);
    KEEP(v12.shaderInputAttachmentArrayNonUniformIndexing);
    KEEP(v12.shaderUniformTexelBufferArrayNonUniformIndexing);
    KEEP(v12.shaderStorageTexelBufferArrayNonUniformIndexing);
    KEEP(v12.descriptorBindingUniformBufferUpdateAfterBind);
    KEEP(v12.descriptorBindingSampledImageUpdateAfterBind);
    KEEP(v12.descriptorBindingStorageImageUpdateAfterBind);
    KEEP(v12.descriptorBindingStorageBufferUpdateAfterBind);
    KEEP(v12.descriptorBindingUniformTexelBufferUpdateAfterBind);
    KEEP(v12.descriptorBindingStorageTexelBufferUpdateAfterBind);
    KEEP(v12.descriptorBindingUpdateUnusedWhilePending);
    KEEP(v12.descriptorBindingPartiallyBound);
    KEEP(v12.descriptorBindingVariableDescriptorCount);
    KEEP(v12.runtimeDescriptorArray);
    KEEP(v12.imagelessFramebuffer);
    KEEP(v12.timelineSemaphore);
    KEEP(v12.shaderOutputViewportIndex);
    KEEP(v12.shaderOutputLayer);
    KEEP(v12.separateDepthStencilLayouts);
    KEEP(v12.samplerMirrorClampToEdge);
    KEEP(v12.drawIndirectCount);
    KEEP(v12.hostQueryReset);
    KEEP(v12.shaderFloat16);
    KEEP(v12.shaderInt8);
    KEEP(v12.storageBuffer8BitAccess);
    KEEP(v12.uniformAndStorageBuffer8BitAccess);
    KEEP(v12.storagePushConstant8);
    KEEP(v12.scalarBlockLayout);
    KEEP(v12.uniformBufferStandardLayout);
    KEEP(v13.pipelineCreationCacheControl);
    KEEP(v13.inlineUniformBlock);
    KEEP(v13.descriptorBindingInlineUniformBlockUpdateAfterBind);
    KEEP(v13.privateData);
    KEEP(v13.maintenance4);
    KEEP(v13.synchronization2);
    KEEP(v13.dynamicRendering);
    KEEP(v13.shaderDemoteToHelperInvocation);
    KEEP(v13.shaderTerminateInvocation);
    KEEP(v13.shaderIntegerDotProduct);
    KEEP(v14.rectangularLines);
    KEEP(v14.bresenhamLines);
    KEEP(v14.smoothLines);
    KEEP(v14.stippledRectangularLines);
    KEEP(v14.stippledBresenhamLines);
    KEEP(v14.stippledSmoothLines);
    KEEP(v14.vertexAttributeInstanceRateDivisor);
    KEEP(v14.vertexAttributeInstanceRateZeroDivisor);
    KEEP(v14.hostImageCopy);
    KEEP(v14.maintenance5);
    KEEP(v14.maintenance6);
    KEEP(v14.pushDescriptor);
    KEEP(v14.dynamicRenderingLocalRead);
    KEEP(v14.shaderExpectAssume);
    KEEP(v14.shaderFloatControls2);
#undef KEEP
    return out;
}
