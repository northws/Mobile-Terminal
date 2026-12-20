/* Trusted guest only. One forked renderer child owns one connection and all
 * of its driver objects. No native pointer is accepted as an object ID. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#define UML_SERVER_READAHEAD
#include "wire.h"
#ifdef __ANDROID__
#include <android/hardware_buffer.h>
#endif
#include <dlfcn.h>
#include <stdio.h>
static _Noreturn void fail(void) { _exit(0); }
/* The worker selects one backend before reading any commands. Only the
 * bundled KGSL ICD is permitted. Never fall through to system Vulkan when
 * Turnip was requested, including when an entry point is missing. */
static PFN_vkGetInstanceProcAddr turnip;
static VkInstance active_instance;
static uint32_t active_api = VK_API_VERSION_1_1;
// Handwritten extension helpers also run in the single-threaded worker.
// Cache per call site, invalidating when a driver recycles an instance handle.
static uint64_t instance_generation;
struct driver_entry { VkInstance instance; uint64_t generation; PFN_vkVoidFunction fn; };
static inline PFN_vkVoidFunction cached_proc(struct driver_entry *slot, const char *name) {
    if (!slot->fn || slot->instance != active_instance || slot->generation != instance_generation) {
        slot->fn = (turnip ? turnip : vkGetInstanceProcAddr)(active_instance, name);
        if (!slot->fn) fail();
        slot->instance = active_instance;
        slot->generation = instance_generation;
    }
    return slot->fn;
}
#define CACHED_PROC(name) __extension__ ({ static struct driver_entry proc; \
    (PFN_##name)cached_proc(&proc, #name); })
#define MODERN(name) (active_api >= VK_API_VERSION_1_2 ? CACHED_PROC(name) : (fail(), (PFN_##name)NULL))
#define DRIVER(name) (turnip ? CACHED_PROC(name) : name)
static void limit_properties(VkPhysicalDeviceProperties *props) {
    if (props->apiVersion > active_api) props->apiVersion = active_api;
    if (turnip) {
        char name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
        memcpy(name, props->deviceName, sizeof(name));
        snprintf(props->deviceName, sizeof(props->deviceName), "Turnip %.245s", name);
    }
}
static void input(void *p, size_t n) { memcpy(p, pull(n), n); }
static void output(const void *p, size_t n) { push(p, n); }
static bool present(bool unused) {
    (void)unused;
    uint8_t flag;
    input(&flag, 1);
    if (flag > 1) fail();
    return flag;
}
static void string_field(const char **field) {
    uint32_t n;
    input(&n, sizeof(n));
    *field = n ? pull(n) : NULL;
    if (n && (*field)[n-1]) fail();
}
static _Alignas(8) uint8_t scratch[MAX_PACKET];
static size_t used;
static void *alloc_zero(size_t n) {
    size_t pos = (used + 7u) & ~(size_t)7u;
    if (n > MAX_PACKET - pos) fail();
    used = pos + n;
    return memset(scratch + pos, 0, n);
}
static bool scan_enabled, sync_enabled;
static VkPhysicalDevice scan_gpu;
struct object {
    uintptr_t handle;
    VkInstance instance;
    PFN_vkVoidFunction *dispatch;
    unsigned type, family;
    unsigned parent, child, prev, sibling;
    bool scan, sync_fd, fresh, addresses, replay, external_dedicated;
    VkExternalMemoryHandleTypeFlagBits external;
    uint32_t external_index;
    struct ext_image_desc image_desc;
    VkMemoryRequirements image_req;
#ifdef __ANDROID__
    struct AHardwareBuffer *shared_ahb;
#endif
    bool timeline, joint_sem, joint_fence, temporary_fence;
    uint32_t external_sem, native_sem, native_fence;
    VkFormat format;
    VkPhysicalDevice gpu;
    uint64_t allocation, mapped, owner;
    uint8_t *ptr, *shadow;
};
static struct object table[MAX_OBJECTS];
static unsigned next = 1, free_head;
static bool recycle;
static struct object *lookup(uint64_t id, unsigned type) {
    if (!id || id >= next || !table[id].handle || table[id].type != type) fail();
    /* A loader may have more than one live instance on the connection.
     * Resolve driver functions against the owner of the dispatchable ID. */
    if (table[id].instance) active_instance = table[id].instance;
    return &table[id];
}
static struct object *dispatch_owner(uint64_t id, unsigned type) {
    struct object *obj = lookup(id, type);
    if (type == T_VkCommandBuffer) obj = lookup(obj->parent, T_VkCommandPool);
    if (type == T_VkQueue || type == T_VkCommandBuffer) obj = lookup(obj->owner, T_VkDevice);
    if (type == T_VkPhysicalDevice) obj = lookup(obj->parent, T_VkInstance);
    if (!obj->dispatch) fail();
    return obj;
}
static PFN_vkVoidFunction entry(struct object *owner, unsigned op) {
    if (!owner->dispatch[op]) fail();
    return owner->dispatch[op];
}
static uint64_t shadow_bytes;
static void drop_shadow(struct object *obj) {
    if (!obj->shadow) return;
    shadow_bytes -= obj->mapped;
    free(obj->shadow);
    obj->shadow = NULL;
}
/* Parent links cover implicit frees (pool reset/destruction, queues and
 * physical devices). ResetCommandPool preserves command buffer identities. */
static void adopt(unsigned parent, unsigned id) {
    if (!id || !parent || table[id].parent == parent) return;
    if (table[id].parent || parent == id || parent >= next || !table[parent].handle) fail();
    unsigned old = table[parent].child;
    if (old) table[old].prev = id;
    table[id].sibling = old;
    table[id].parent = parent;
    table[parent].child = id;
}
static void forget(uintptr_t id) {
    if (!id) return;
    if (id >= next || !table[id].handle) fail();
    struct object *obj = &table[id];
    while (obj->child) forget(obj->child);
    if (obj->prev) table[obj->prev].sibling = obj->sibling;
    else if (obj->parent) table[obj->parent].child = obj->sibling;
    if (obj->sibling) table[obj->sibling].prev = obj->prev;
    drop_shadow(obj);
    free(obj->dispatch);
#ifdef __ANDROID__
    if (obj->shared_ahb) AHardwareBuffer_release(obj->shared_ahb);
#endif
    *obj = (struct object){.sibling = free_head};
    if (recycle) free_head = id;
}
static void forget_instance(uintptr_t id) {
    ++instance_generation;
    forget(id);
    active_instance = VK_NULL_HANDLE;
    for (unsigned i=1; i<next; ++i) if (table[i].type == T_VkInstance && table[i].handle) {
        active_instance = (VkInstance)table[i].handle;
        break;
    }
}
static void forget_children(uintptr_t id) {
    while (table[id].child) forget(table[id].child);
}
static void forget_list(const uintptr_t *ids, uint32_t count, uintptr_t parent) {
    for (uint32_t i=0; i<count; ++i) {
        if (!ids[i]) continue;
        if (ids[i] >= next || table[ids[i]].parent != parent) fail();
        forget(ids[i]);
    }
}
static void objects(void *p, size_t count, unsigned type, bool dispatchable) {
    (void)dispatchable;
    for (size_t i=0; i<count; i++) {
        uintptr_t id;
        uint8_t *slot = (uint8_t *)p + 8*i;
        memcpy(&id, slot, 8);
        if (id) memcpy(slot, &lookup(id, type)->handle, 8);
    }
}
static uintptr_t store(uintptr_t handle, unsigned type) {
    if (!handle) return 0;
    /* Repeated enumeration and queue queries must keep loader identity. */
    if (type == T_VkPhysicalDevice || type == T_VkQueue)
        for (unsigned i=1; i<next; ++i)
            if (table[i].handle == handle && table[i].type == type && table[i].instance == active_instance) return i;
    unsigned id = free_head;
    if (id) free_head = table[id].sibling;
    else {
        if (next >= MAX_OBJECTS) fail();
        id = next++;
    }
    table[id] = (struct object){ .handle=handle, .type=type, .fresh=true,
        .instance=type == T_VkInstance ? (VkInstance)handle : active_instance,
        .gpu=type == T_VkDevice ? scan_gpu : NULL,
        .scan=type == T_VkDevice && scan_enabled, .sync_fd=type == T_VkDevice && sync_enabled };
    return id;
}
static void output_children(void *p, size_t count, unsigned type, uintptr_t parent) {
    for (size_t i=0; i<count; i++) {
        uintptr_t handle;
        memcpy(&handle, (uint8_t *)p + 8*i, 8);
        uintptr_t id = store(handle, type);
        adopt(parent, id);
        if (recycle && table[id].fresh && (type == T_VkPhysicalDevice || type == T_VkQueue)) {
            table[id].fresh = false;
            id |= UML_FRESH_HANDLE;
        }
        output(&id, 8);
    }
}
static void output_objects(void *p, size_t count, unsigned type, bool dispatchable) {
    (void)dispatchable;
    output_children(p, count, type, 0);
}
static void register_queue(uintptr_t id, VkQueue queue, uint32_t family) {
    if (!queue) return;
    struct object *obj = lookup(store((uintptr_t)queue, T_VkQueue), T_VkQueue);
    adopt(id, obj - table);
    obj->owner = id;
    obj->family = family;
}
static void device_addresses(uintptr_t id, bool capture) {
    struct object *obj = lookup(id, T_VkDevice);
    if (!obj->addresses || (capture && !obj->replay)) fail();
}
static void output_memory(VkDeviceMemory memory, uint64_t size) {
    uintptr_t id = store((uintptr_t)memory, T_VkDeviceMemory);
    if (id) table[id].allocation = size;
    output(&id, sizeof(id));
}
static void mapping(uint32_t op) {
    struct mapping_request r;
    input(&r, sizeof(r));
    struct object *obj = lookup(r.memory, T_VkDeviceMemory);
    VkDevice device = (VkDevice)lookup(r.device, T_VkDevice)->handle;
    VkDeviceMemory memory = (VkDeviceMemory)obj->handle;
    if (op == MAP || op == MAP_DELTA) {
        check_end();
        if (obj->ptr || r.offset >= obj->allocation) fail();
        uint64_t left = obj->allocation - r.offset;
        if (r.size == VK_WHOLE_SIZE) r.size = left;
        if (!r.size || r.size > left) fail();
        void *ptr = NULL;
        bool delta = op == MAP_DELTA;
        uint8_t *shadow = NULL;
        if (delta && r.size <= UML_MAP_LIMIT && r.size <= UML_SHADOW_BUDGET - shadow_bytes)
            shadow = calloc(1, r.size);
        VkResult status = (delta ? !shadow : r.size > MAX_MAPPING) ? VK_ERROR_MEMORY_MAP_FAILED :
            active_api == VK_API_VERSION_1_4 ? MODERN(vkMapMemory2)(device, &(VkMemoryMapInfo){
                .sType=VK_STRUCTURE_TYPE_MEMORY_MAP_INFO, .memory=memory, .offset=r.offset, .size=r.size}, &ptr) :
            DRIVER(vkMapMemory)(device, memory, r.offset, r.size, 0, &ptr);
        output(&status, sizeof(status));
        if (status == VK_SUCCESS) {
            obj->owner = r.device;
            obj->ptr = ptr;
            obj->mapped = r.size;
            output(&r.size, 8);
            if (delta) {
                obj->shadow = shadow;
                shadow_bytes += r.size;
            } else output(ptr, r.size);
        } else free(shadow);
        return;
    }
    if (!obj->ptr || obj->owner != r.device || r.offset > obj->mapped || r.size > obj->mapped-r.offset) fail();
    if (op == UPLOAD_RANGE || op == DOWNLOAD_RANGE) {
        if (!obj->shadow || !r.size || r.size > UML_MAP_CHUNK) fail();
        if (op == UPLOAD_RANGE) get_range(obj->ptr+r.offset, obj->shadow+r.offset, r.size);
        else {
            const void *copy = push(obj->ptr+r.offset, r.size);
            memcpy(obj->shadow+r.offset, copy, r.size);
        }
    } else if (op == UPLOAD_DELTA || op == DOWNLOAD_DELTA || op == UPLOAD_SPANS || op == DOWNLOAD_SPANS) {
        if (!obj->shadow || !r.size || r.size > UML_MAP_CHUNK) fail();
        if (op == UPLOAD_DELTA || op == UPLOAD_SPANS)
            get_changes(obj->ptr+r.offset, obj->shadow+r.offset, r.size, op == UPLOAD_SPANS);
        else put_changes(obj->ptr+r.offset, obj->shadow+r.offset, r.size, op == DOWNLOAD_SPANS);
    } else if (obj->shadow && op != UNMAP) fail();
    else if (op == UPLOAD) input(obj->ptr+r.offset, r.size);
    else if (op == DOWNLOAD) output(obj->ptr+r.offset, r.size);
    else if (op == UNMAP) {
        if (active_api == VK_API_VERSION_1_4) {
            VkMemoryUnmapInfo info = {.sType=VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO, .memory=memory};
            if (MODERN(vkUnmapMemory2)(device, &info) != VK_SUCCESS) fail();
        } else DRIVER(vkUnmapMemory)(device, memory);
        drop_shadow(obj);
        obj->ptr = NULL;
        obj->mapped = 0;
    } else fail();
    check_end();
}
static bool interop_api;
#include "host14.h"
static VkExternalMemoryHandleTypeFlagBits external_type(VkPhysicalDevice gpu, uint32_t n, const VkExtensionProperties *props);
#include "sync-wire.h"
static struct sync_caps binary_caps(VkPhysicalDevice gpu,uint32_t n,const VkExtensionProperties *props);
static struct sync_caps fence_caps(VkPhysicalDevice gpu,uint32_t n,const VkExtensionProperties *props);
#include "query-host.h"
#define UML_COPY_SERVER
#include "host-copy.h"
#ifdef __ANDROID__
#include "scanout.h"
#else
#define create_device vkCreateDevice
static void scanout(uint32_t op) {
    struct scan_request r;
    input(&r, sizeof(r));
    if (op != SCAN_ALLOC && op != SCAN_ALLOC_BGRA) fail();
    check_end();
    struct scan_reply reply = {.status = VK_ERROR_FEATURE_NOT_PRESENT};
    output(&reply, sizeof(reply));
}
#endif
#include "external-host.h"
#include "image-host.h"
#include "server.inc"
void uml_icd_serve(int fd, uint32_t driver) {
    if (driver == UML_TURNIP_MAGIC) {
        void *lib = dlopen("libvulkan_freedreno.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) fail();
        turnip = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
        if (!turnip) fail();
    } else if (driver != UML_ICD_MAGIC) fail();
    stream = fd;
    buffered.pos = buffered.end = 0;
    uint32_t acks[64] = {0};
    size_t pending = 0;
    for (;;) {
        uint32_t op;
        transfer(&op, 4, false);
        receive_packet();
        used = outgoing.len = 0;
        if (op == EXT_LEASE) {
            if (next != 1 || active_instance || incoming.len) fail();
            external_lease(driver);
            fail();
        } else if (op >= EXT_BUFFER_CAPS && op <= EXT_SEM_IMPORT) external_dispatch(op);
        else if (op >= FENCE_CAPS && op <= FENCE_IMPORT) fence_dispatch(op);
        else if (op >= SYNC_CAPS && op <= SYNC_IMPORT) sync_dispatch(op);
        else if (op >= EXT_IMAGE_CAPS && op <= EXT_IMAGE_ALLOC) shared_image_dispatch(op);
        else if (op >= SCAN_ALLOC) scanout(op);
        else if (op >= MAP || (op >= MAP_DELTA && op <= DOWNLOAD_SPANS)) mapping(op);
        else if (op >= COPY_CAPS && op <= COPY_TO_HOST) image_transfer(op);
        else if (op == ENABLE_REUSE) { check_end(); recycle = true; }
        else if (op == NEGOTIATE_API) negotiate_api();
        else if (op == PROPERTIES_14 || op == FEATURES_14) query14(op);
        else if (op == IMAGE_FORMAT_2) image_format_2();
        else if (op == QUERY_11) query_11();
        else if (op == DEDICATED_ALLOC || op == ADDRESS_ALLOC) dedicated_allocate(op);
        else dispatch(op);
        /* Only postpone an ACK if the next entire request is already here.
         * Never wait for more input with a client blocked on our reply. */
        if (!outgoing.len) ++pending;
        size_t available = buffered.end - buffered.pos;
        if (!outgoing.len && pending < 64 && available >= 8 && !sync_export_lost) {
            uint32_t bytes;
            memcpy(&bytes, buffered.data + buffered.pos + 4, 4);
            if (bytes <= available - 8) continue;
        }
        if (outgoing.len) send_packet(acks, pending * sizeof(*acks), &outgoing.len, 4, outgoing.data, outgoing.len);
        else transfer(acks, pending * sizeof(*acks), true);
        pending = 0;
        /* One renderer owns every object on this stream. On an irreversible
         * transfer failure, never dispatch a wait against the reset payload. */
        if (sync_export_lost) fail();
    }
}
