/* Both peers use the same pinned Vulkan registry and little-endian LP64 ABI.
 * The initial version/magic pair is consumed by the private vtest listener. */
#pragma once
#include <stdint.h>
#define UML_ICD_MAGIC 0x55494344u
#define UML_TURNIP_MAGIC 0x55545531u
#define UML_ICD_VERSION 1u
#define MAX_PACKET (16u << 20)
#define MAX_MAPPING (MAX_PACKET - 4096)
/* Negotiated separately from the Vulkan API. Legacy MAP and WSI sizes stay fixed. */
#define UML_FRESH_HANDLE (UINT64_C(1) << 63)
/* A guest OPAQUE_FD is an independent connection. Its peer owns only the
 * native object and a random name, never a driver instance or device. */
#define UML_EXT_MEMORY (1u << 15)
#define UML_EXT_SEMAPHORE (1u << 16)
#define UML_REPLICATED_EXT (1u << 17)
#define UML_REPLICATED_FEATURE (1u << 18)
/* Only in NEGOTIATE_API / COPY_CAPS. Older guests ignore this bit. */
/* Extra pNext trailers are used only after a round-trip capability echo. */
#define UML_MAINT2_API (1u << 31)
#define UML_DESKTOP_API (1u << 30)
#define UML_INTEROP_API (1u << 23)
#define UML_RESOLVE_API (1u << 24)
#define UML_SHADER_API (1u << 25)
#define UML_TIMELINE_API (1u << 26)
#define UML_EXT_API (1u << 27)
enum { EXT_LEASE = 840, EXT_BUFFER_CAPS, EXT_ALLOC, EXT_PUBLISH, EXT_SEM_EXPORT, EXT_SEM_IMPORT };
enum { EXT_IMAGE_CAPS = 850, EXT_IMAGE_CREATE, EXT_IMAGE_REQUIREMENTS, EXT_IMAGE_ALLOC };
/* 2D optimal, one level/layer/sample, exclusive sharing, no image flags. */
struct ext_image_desc { uint32_t format, width, height, usage; };
struct ext_ticket { uint32_t magic, driver; uint8_t key[32]; };
struct ext_alloc {
    uint64_t device, size, buffer;
    uint32_t index, importing;
    struct ext_ticket ticket;
};
#define UML_COPY_BIT (1u << 28)
#define UML_RESOURCE_BIT (1u << 29)
/* QUERY_EXTENSIONS only. Old peers keep their 4096-byte delta records. */
#define UML_MAP_SPANS_BIT (1u << 28)
#define UML_MAP_RANGE_BIT (1u << 31)
#define UML_MAP_DELTA_BIT (1u << 30)
#define UML_MAP_CHUNK (8u << 20)
#define UML_MAP_LIMIT (128u << 20)
#define UML_SHADOW_BUDGET (256u << 20)
#define UML_MAP_PAGE 4096u
enum { COPY_CAPS = 820, COPY_FORMAT, COPY_FROM_HOST, COPY_TO_HOST, ADDRESS_ALLOC };
enum { MAP_DELTA = 810, UPLOAD_DELTA, DOWNLOAD_DELTA, UPLOAD_RANGE, DOWNLOAD_RANGE, UPLOAD_SPANS, DOWNLOAD_SPANS };
#define MAX_OBJECTS 65536u
/* Additive opcodes keep the original 1.0 stream usable on existing disks. */
enum { QUERY_11 = 800, DEDICATED_ALLOC, IMAGE_FORMAT_2, NEGOTIATE_API, PROPERTIES_14, FEATURES_14, ENABLE_REUSE };
struct query_request {
    uint64_t id, object;
    uint32_t type;
};
enum { QUERY_PROPERTIES, QUERY_BUFFER, QUERY_IMAGE, QUERY_FEATURES, QUERY_MAINTENANCE_3, QUERY_FEATURES_11, QUERY_PROPERTIES_11, QUERY_EXTENSIONS };
enum { MAP = 1000, UNMAP, UPLOAD, DOWNLOAD, SCAN_ALLOC, SCAN_ACQUIRE, SCAN_PRESENT, SCAN_FREE, SCAN_ALLOC_BGRA };
#define MAX_WAITS 64u
/* Keep guest surface capabilities and host scanout validation in sync. */
#define UML_SCAN_ALPHA (1u << 31) /* Allocation only, stripped before VkImage creation. */
#define UML_WSI_USAGE (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | \
                       VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | \
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT)
struct scan_request {
    uint64_t device, queue, image, signal, fence, timeout;
    uint32_t family, width, height, usage, waits;
};
struct scan_reply { int32_t status; uint32_t key[4]; uint64_t image; };
struct mapping_request { uint64_t device, memory, offset, size; };
void uml_icd_serve(int fd, uint32_t driver);
