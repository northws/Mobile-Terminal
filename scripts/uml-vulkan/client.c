#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define VK_USE_PLATFORM_WAYLAND_KHR
/* Private guest ICD. The Vulkan loader writes a dispatch pointer into each
 * dispatchable wrapper. Neither that pointer nor Android handles go on wire. */
#include "wire.h"
#include <vulkan/vk_icd.h>
#include <pthread.h>
#include <setjmp.h>
#include <sys/un.h>
#include <sys/time.h>
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static jmp_buf failed;
static bool lost;
static VK_LOADER_DATA handles[MAX_OBJECTS];
static _Noreturn void fail(void) {
    if (stream >= 0) close(stream);
    stream = -1;
    lost = true;
    longjmp(failed, 1);
}
static void connect_renderer(void) {
    if (lost) fail();
    if (stream >= 0) return;
    struct sockaddr_un addr = {.sun_family=AF_UNIX, .sun_path="/tmp/.virgl_test"};
#ifdef UML_ICD_TEST
    const char *path = getenv("UML_TEST_SOCKET");
    if (!path || strlen(path) >= sizeof(addr.sun_path)) fail();
    strcpy(addr.sun_path, path);
#endif
    stream = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct timeval timeout = {.tv_sec=30};
    if (stream < 0 || setsockopt(stream, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(stream, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        connect(stream, (struct sockaddr *)&addr, sizeof(addr))) fail();
    uint32_t hello[] = {UML_ICD_VERSION, UML_ICD_MAGIC};
    const char *driver = getenv("UML_VK_DRIVER");
    if (driver && !strcmp(driver, "turnip")) hello[1] = UML_TURNIP_MAGIC;
    transfer(hello, sizeof(hello), true);
}
#define BEGIN_CALL(error) \
    pthread_mutex_lock(&lock); \
    if (setjmp(failed)) { pthread_mutex_unlock(&lock); return error; } \
    connect_renderer()
static void call_host(uint32_t op) {
    check_end();
    uint32_t header[] = {op, outgoing.len};
    transfer(header, sizeof(header), true);
    transfer(outgoing.data, outgoing.len, true);
    outgoing.len = 0;
    receive_packet();
}
static void end_call(void) { check_end(); pthread_mutex_unlock(&lock); }
static void input(const void *p, size_t n) { push(p, n); }
static void output(void *p, size_t n) { memcpy(p, pull(n), n); }
static bool present(bool value) {
    uint8_t flag = value;
    input(&flag, 1);
    return value;
}
static void string_field(const char **field) {
    uint32_t n = *field ? strnlen(*field, MAX_PACKET) + 1 : 0;
    input(&n, sizeof(n));
    if (n) input(*field, n);
    *field = NULL;
}
static uintptr_t object_id(uintptr_t h, bool dispatchable) {
    if (!h || !dispatchable) return h;
    if (h <= (uintptr_t)handles || h >= (uintptr_t)(handles + MAX_OBJECTS)) fail();
    return (h - (uintptr_t)handles) / sizeof(*handles);
}
static void send_object(uintptr_t h, bool dispatchable) {
    uintptr_t id = object_id(h, dispatchable);
    input(&id, 8);
}
static void objects(void *p, size_t count, unsigned type, bool dispatchable) {
    (void)type;
    if (!dispatchable) return;
    for (size_t i=0; i<count; i++) {
        uint8_t *slot = (uint8_t *)p + 8*i;
        uintptr_t h;
        memcpy(&h, slot, 8);
        uintptr_t id = object_id(h, true);
        memcpy(slot, &id, 8);
    }
}
static void output_objects(void *p, size_t count, unsigned type, bool dispatchable) {
    (void)type;
    for (size_t i=0; i<count; i++) {
        uintptr_t id;
        output(&id, 8);
        if (id >= MAX_OBJECTS) fail();
        if (id && dispatchable) {
            if (!handles[id].loaderMagic) set_loader_magic_value(handles + id);
            id = (uintptr_t)(handles + id);
        }
        memcpy((uint8_t *)p + 8*i, &id, 8);
    }
}
/* Keep a snapshot to avoid writing stale host-visible bytes back after GPU
 * work. This experimental path targets serial, explicitly synchronized jobs. */
struct mapping {
    struct mapping_request r;
    uint8_t *data, *last;
    struct mapping *next;
};
static struct mapping *maps;
static void sync_one(struct mapping *m, bool upload) {
    struct mapping_request r = m->r;
    if (upload) {
        if (!memcmp(m->data, m->last, r.size)) return;
        size_t end = r.size;
        while (m->data[r.offset] == m->last[r.offset]) ++r.offset;
        while (m->data[end-1] == m->last[end-1]) --end;
        r.size = end - r.offset;
        input(&r, sizeof(r));
        input(m->data+r.offset, r.size);
        call_host(UPLOAD);
        memcpy(m->last+r.offset, m->data+r.offset, r.size);
    } else {
        input(&r, sizeof(r));
        call_host(DOWNLOAD);
        const uint8_t *bytes = pull(r.size);
        if (!memcmp(m->data, m->last, r.size)) memcpy(m->data, bytes, r.size);
        else for (size_t i=0; i<r.size; ++i)
            if (m->data[i] == m->last[i]) m->data[i] = bytes[i];
        memcpy(m->last, bytes, r.size);
    }
    check_end();
}
static void sync_mappings(bool upload) {
    for (struct mapping *m=maps; m; m=m->next) sync_one(m, upload);
}
static void drop_map(VkDeviceMemory memory) {
    for (struct mapping **link=&maps; *link; link=&(*link)->next) {
        struct mapping *m = *link;
        if (m->r.memory != (uintptr_t)memory) continue;
        sync_one(m, true);
        input(&m->r, sizeof(m->r));
        call_host(UNMAP);
        *link = m->next;
        free(m->data);
        free(m);
        return;
    }
}
static VkResult wrap_vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
                                  VkDeviceSize size, VkMemoryMapFlags flags, void **data) {
    if (flags || !data) return VK_ERROR_MEMORY_MAP_FAILED;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct mapping_request r = {object_id((uintptr_t)device, true), (uintptr_t)memory, offset, size};
    input(&r, sizeof(r));
    call_host(MAP);
    VkResult status;
    output(&status, sizeof(status));
    if (status == VK_SUCCESS) {
        output(&r.size, 8);
        if (!r.size || r.size > MAX_MAPPING) fail();
        struct mapping *m = calloc(1, sizeof(*m));
        if (!m || posix_memalign((void **)&m->data, 4096, 2*r.size)) { free(m); fail(); }
        r.offset = 0;
        m->r = r;
        m->last = m->data + r.size;
        output(m->data, r.size);
        memcpy(m->last, m->data, r.size);
        m->next = maps;
        maps = m;
        *data = m->data;
    }
    end_call();
    return status;
}
static void wrap_vkUnmapMemory(VkDevice device, VkDeviceMemory memory) {
    (void)device;
    BEGIN_CALL();
    drop_map(memory);
    end_call();
}
static VkResult enumerate(uint32_t *n, void *out, const void *items, uint32_t count, size_t size) {
    if (!out) { *n = count; return VK_SUCCESS; }
    if (*n > count) *n = count;
    memcpy(out, items, *n * size);
    return *n < count ? VK_INCOMPLETE : VK_SUCCESS;
}
static VkResult wrap_vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *n, VkExtensionProperties *p) {
    const VkExtensionProperties props[] = {
        {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_SPEC_VERSION},
        {VK_KHR_DEVICE_GROUP_CREATION_EXTENSION_NAME, VK_KHR_DEVICE_GROUP_CREATION_SPEC_VERSION},
        {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_SURFACE_SPEC_VERSION},
        {VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME, VK_KHR_WAYLAND_SURFACE_SPEC_VERSION},
    };
    return layer ? VK_ERROR_LAYER_NOT_PRESENT : enumerate(n, p, props, sizeof(props)/sizeof(*p), sizeof(*p));
}
static VkResult wrap_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice gpu, const char *layer, uint32_t *n, VkExtensionProperties *p) {
    if (layer) return VK_ERROR_LAYER_NOT_PRESENT;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_EXTENSIONS};
    input(&q, sizeof(q));
    call_host(QUERY_11);
    uint32_t bits;
    output(&bits, sizeof(bits));
    end_call();
    VkExtensionProperties props[12] = {
        {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_SWAPCHAIN_SPEC_VERSION},
        {VK_KHR_BIND_MEMORY_2_EXTENSION_NAME, VK_KHR_BIND_MEMORY_2_SPEC_VERSION},
        {VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME, VK_KHR_GET_MEMORY_REQUIREMENTS_2_SPEC_VERSION},
        {VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, VK_KHR_DEDICATED_ALLOCATION_SPEC_VERSION},
        {VK_KHR_MAINTENANCE_1_EXTENSION_NAME, VK_KHR_MAINTENANCE_1_SPEC_VERSION},
        {VK_KHR_MAINTENANCE_3_EXTENSION_NAME, VK_KHR_MAINTENANCE_3_SPEC_VERSION},
        {VK_KHR_STORAGE_BUFFER_STORAGE_CLASS_EXTENSION_NAME, VK_KHR_STORAGE_BUFFER_STORAGE_CLASS_SPEC_VERSION},
        {VK_KHR_16BIT_STORAGE_EXTENSION_NAME, VK_KHR_16BIT_STORAGE_SPEC_VERSION},
        {VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_EXTENSION_NAME, VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_SPEC_VERSION},
        {VK_KHR_VARIABLE_POINTERS_EXTENSION_NAME, VK_KHR_VARIABLE_POINTERS_SPEC_VERSION},
    };
    unsigned count = sizeof(props)/sizeof(*p) - 2;
    if (bits & FORMAT_LIST) props[count++] = (VkExtensionProperties){VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME, VK_KHR_IMAGE_FORMAT_LIST_SPEC_VERSION};
    if (bits & PROVOKING) props[count++] = (VkExtensionProperties){VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, VK_EXT_PROVOKING_VERTEX_SPEC_VERSION};
    return enumerate(n, p, props, count, sizeof(*p));
}
// Each device has its own dispatch wrapper, never reused in this connection.
struct wsi_device { VkPhysicalDevice gpu; uint32_t family; };
static struct wsi_device devices[MAX_OBJECTS];
struct wsi_queue { VkDevice device; uint32_t family, index; };
static struct wsi_queue queues[MAX_OBJECTS];
static void wsi_register(VkDevice device, VkPhysicalDevice gpu, uint32_t family) {
    devices[(VK_LOADER_DATA *)device - handles] = (struct wsi_device){gpu, family};
}
static VkResult wrap_vkEnumerateInstanceLayerProperties(uint32_t *n, VkLayerProperties *p) {
    (void)p;
    *n = 0;
    return VK_SUCCESS;
}
static VkResult wrap_vkEnumerateDeviceLayerProperties(VkPhysicalDevice gpu, uint32_t *n, VkLayerProperties *p) {
    (void)gpu;
    return wrap_vkEnumerateInstanceLayerProperties(n, p);
}
static PFN_vkVoidFunction lookup(const char *name);
static PFN_vkVoidFunction wrap_vkGetDeviceProcAddr(VkDevice device, const char *name) {
    (void)device;
    return lookup(name);
}
static PFN_vkVoidFunction wrap_vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    (void)instance;
    return lookup(name);
}
#define ENTRY(fn) if (!strcmp(name, #fn)) return (PFN_vkVoidFunction)wrap_##fn
static uint32_t wsi_family(VkPhysicalDevice gpu, const VkDeviceCreateInfo *info);
static uint32_t device_features(VkDeviceCreateInfo *ci);
static VkResult allocate_chain(VkDevice device, const VkMemoryAllocateInfo *info, VkDeviceMemory *out);
static void send_conversion(const void *next) {
    const VkBaseInStructure *p = next;
    for (int i = 0; p && i < 32; ++i, p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO) {
            const VkSamplerYcbcrConversionInfo *info = (const void *)p;
            input(&info->conversion, 8);
            return;
        }
    }
}
static const void *find_next(const void *chain, VkStructureType type) {
    const VkBaseInStructure *p = chain;
    for (int i = 0; p && i < 32; ++i, p = p->pNext) if (p->sType == type) return p;
    return NULL;
}
static void send_formats(const void *chain) {
    const VkImageFormatListCreateInfo *list = find_next(chain, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
    if (!list || !list->viewFormatCount) return;
    input(&list->viewFormatCount, 4);
    input(list->pViewFormats, checked_size(list->viewFormatCount, sizeof(VkFormat)));
}
static void send_multiview(const void *chain) {
    const VkRenderPassMultiviewCreateInfo *v = find_next(chain, VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO);
    if (!v) return;
    uint32_t counts[] = {v->subpassCount, v->dependencyCount, v->correlationMaskCount};
    input(counts, sizeof(counts));
    if (counts[0]) input(v->pViewMasks, checked_size(counts[0], 4));
    if (counts[1]) input(v->pViewOffsets, checked_size(counts[1], 4));
    if (counts[2]) input(v->pCorrelationMasks, checked_size(counts[2], 4));
}
static void send_raster(const VkGraphicsPipelineCreateInfo *ci, uint32_t count) {
    for (uint32_t i=0; i<count; ++i) {
        const VkPipelineRasterizationStateCreateInfo *r = ci[i].pRasterizationState;
        const VkPipelineRasterizationProvokingVertexStateCreateInfoEXT *pv = r ?
            find_next(r->pNext, VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT) : NULL;
        if (pv) { input(&i, 4); input(&pv->provokingVertexMode, 4); }
    }
}
#include "client14.h"
#include "client.inc"
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name) {
    return wrap_vkGetInstanceProcAddr(instance, name);
}
VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *version) {
    if (*version < 2) return VK_ERROR_INCOMPATIBLE_DRIVER;
    if (*version > 3) *version = 3;
    return VK_SUCCESS;
}
__attribute__((destructor)) static void disconnect_renderer(void) {
    if (stream >= 0) close(stream);
    while (maps) {
        struct mapping *m = maps;
        maps = m->next;
        free(m->data);
        free(m);
    }
}
