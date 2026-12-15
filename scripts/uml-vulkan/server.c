/* Trusted guest only. One forked renderer child owns one connection and all
 * of its driver objects. No native pointer is accepted as an object ID. */
#include "wire.h"
#include <dlfcn.h>
#include <stdio.h>
static _Noreturn void fail(void) { _exit(0); }
/* The worker selects one backend before reading any commands. Only the
 * bundled KGSL ICD is permitted. Never fall through to system Vulkan when
 * Turnip was requested, including when an entry point is missing. */
static PFN_vkGetInstanceProcAddr turnip;
static VkInstance active_instance;
static PFN_vkVoidFunction resolve(const char *name) {
    PFN_vkVoidFunction fn = turnip(active_instance, name);
    if (!fn) fail();
    return fn;
}
#define DRIVER(name) (turnip ? (PFN_##name)resolve(#name) : name)
static void limit_properties(VkPhysicalDeviceProperties *props) {
    props->apiVersion = VK_API_VERSION_1_0;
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
struct object {
    uintptr_t handle;
    unsigned type;
    uint64_t allocation, mapped, owner;
    uint8_t *ptr;
};
static struct object table[MAX_OBJECTS];
static unsigned next = 1;
static struct object *lookup(uint64_t id, unsigned type) {
    if (!id || id >= next || !table[id].handle || table[id].type != type) fail();
    return &table[id];
}
static void forget(uintptr_t id) {
    if (id >= next) fail();
    table[id] = (struct object){0};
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
            if (table[i].handle == handle && table[i].type == type) return i;
    if (next >= MAX_OBJECTS) fail();
    table[next] = (struct object){ .handle=handle, .type=type };
    return next++;
}
static void output_objects(void *p, size_t count, unsigned type, bool dispatchable) {
    (void)dispatchable;
    for (size_t i=0; i<count; i++) {
        uintptr_t handle;
        memcpy(&handle, (uint8_t *)p + 8*i, 8);
        uintptr_t id = store(handle, type);
        output(&id, 8);
    }
}
static void record_size(VkDeviceMemory memory, uint64_t size) {
    struct object *obj = lookup(next - 1, T_VkDeviceMemory);
    if (obj->handle != (uintptr_t)memory) fail();
    obj->allocation = size;
}
static void mapping(uint32_t op) {
    struct mapping_request r;
    input(&r, sizeof(r));
    struct object *obj = lookup(r.memory, T_VkDeviceMemory);
    VkDevice device = (VkDevice)lookup(r.device, T_VkDevice)->handle;
    VkDeviceMemory memory = (VkDeviceMemory)obj->handle;
    if (op == MAP) {
        check_end();
        if (obj->ptr || r.offset >= obj->allocation) fail();
        uint64_t left = obj->allocation - r.offset;
        if (r.size == VK_WHOLE_SIZE) r.size = left;
        if (!r.size || r.size > left) fail();
        void *ptr = NULL;
        VkResult status = r.size > MAX_MAPPING ? VK_ERROR_MEMORY_MAP_FAILED :
            DRIVER(vkMapMemory)(device, memory, r.offset, r.size, 0, &ptr);
        output(&status, sizeof(status));
        if (status == VK_SUCCESS) {
            obj->owner = r.device;
            obj->ptr = ptr;
            obj->mapped = r.size;
            output(&r.size, 8);
            output(ptr, r.size);
        }
        return;
    }
    if (!obj->ptr || obj->owner != r.device || r.offset > obj->mapped || r.size > obj->mapped-r.offset) fail();
    if (op == UPLOAD) input(obj->ptr+r.offset, r.size);
    else if (op == DOWNLOAD) output(obj->ptr+r.offset, r.size);
    else if (op == UNMAP) {
        DRIVER(vkUnmapMemory)(device, memory);
        obj->ptr = NULL;
        obj->mapped = 0;
    } else fail();
    check_end();
}
#include "server.inc"
void uml_icd_serve(int fd, uint32_t driver) {
    if (driver == UML_TURNIP_MAGIC) {
        void *lib = dlopen("libvulkan_freedreno.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) fail();
        turnip = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
        if (!turnip) fail();
    } else if (driver != UML_ICD_MAGIC) fail();
    stream = fd;
    for (;;) {
        uint32_t op;
        transfer(&op, 4, false);
        receive_packet();
        used = outgoing.len = 0;
        if (op >= MAP) mapping(op); else dispatch(op);
        transfer(&outgoing.len, 4, true);
        transfer(outgoing.data, outgoing.len, true);
    }
}
