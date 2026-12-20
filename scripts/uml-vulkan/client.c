#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define VK_USE_PLATFORM_WAYLAND_KHR
/* Private guest ICD. The Vulkan loader writes a dispatch pointer into each
 * dispatchable wrapper. Neither that pointer nor Android handles go on wire. */
#define UML_SERVER_READAHEAD
#include "wire.h"
#include <sys/mman.h>
#include <stdatomic.h>
#include <sched.h>
#include <vulkan/vk_icd.h>
#include <pthread.h>
#include <setjmp.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/time.h>
#include <stdio.h>
#include <time.h>
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static void enter_call(void);
#include "private.h"
static jmp_buf failed;
static bool lost;
static int publishing = -1;
static VK_LOADER_DATA handles[MAX_OBJECTS];
static _Noreturn void fail(void) {
    if (publishing >= 0) { close(publishing); publishing = -1; }
    if (stream >= 0) close(stream);
    stream = -1;
    buffered.pos = buffered.end = 0;
    lost = true;
    longjmp(failed, 1);
}
static void connect_renderer(void) {
    if (lost) fail();
    if (stream >= 0) return;
    buffered.pos = buffered.end = 0;
    struct sockaddr_un addr = {.sun_family=AF_UNIX, .sun_path="/tmp/.virgl_test"};
#ifdef UML_ICD_TEST
    const char *path = getenv("UML_TEST_SOCKET");
    if (!path || strlen(path) >= sizeof(addr.sun_path)) fail();
    strcpy(addr.sun_path, path);
#endif
    const struct sockaddr *address = (const struct sockaddr *)&addr;
    socklen_t size = sizeof(addr);
#ifndef UML_ICD_TEST
    struct sockaddr_in host = {.sin_family=AF_INET, .sin_port=htons(4050),
        .sin_addr.s_addr=htonl(0x0a000202)};
    const char *direct = getenv("UML_VTEST_TCP");
    if (direct && !strcmp(direct, "1")) {
        address = (const struct sockaddr *)&host;
        size = sizeof(host);
    }
#endif
    stream = socket(address->sa_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (address->sa_family == AF_INET && setsockopt(stream, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int))) fail();
    struct timeval timeout = {.tv_sec=30};
    if (stream < 0 || setsockopt(stream, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(stream, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        connect(stream, address, size)) fail();
    uint32_t hello[] = {UML_ICD_VERSION, UML_ICD_MAGIC};
    const char *driver = getenv("UML_VK_DRIVER");
    if (driver && !strcmp(driver, "turnip")) hello[1] = UML_TURNIP_MAGIC;
    transfer(hello, sizeof(hello), true);
}
static atomic_uint lock_waiters;
static void enter_call(void) {
    if (!pthread_mutex_trylock(&lock)) return;
    atomic_fetch_add_explicit(&lock_waiters, 1, memory_order_seq_cst);
    pthread_mutex_lock(&lock);
    atomic_fetch_sub_explicit(&lock_waiters, 1, memory_order_relaxed);
}
#define BEGIN_CALL(error) \
    enter_call(); \
    if (setjmp(failed)) { pthread_mutex_unlock(&lock); return error; } \
    connect_renderer()
static struct {
    uint8_t data[256 * 1024];
    uint32_t bytes, count;
    uint64_t sent, batches;
    bool enabled;
} recording;
static void finish_recording(void) {
    if (!recording.count) return;
    uint32_t lengths[64];
    transfer(lengths, recording.count * sizeof(*lengths), false);
    for (uint32_t i = 0; i < recording.count; ++i) if (lengths[i]) fail();
    recording.sent += recording.count;
    ++recording.batches;
    recording.bytes = recording.count = 0;
}
static uint64_t rpc_sequence;
static void call_host(uint32_t op) {
    ++rpc_sequence;
    check_end();
    uint32_t header[] = {op, outgoing.len};
    send_packet(recording.data, recording.bytes, header, sizeof(header), outgoing.data, outgoing.len);
    finish_recording();
    outgoing.len = 0;
    receive_packet();
}
static void record_command(uint32_t op) {
    check_end();
    uint32_t header[] = {op, outgoing.len};
    size_t n = sizeof(header) + outgoing.len;
    if (!recording.enabled || n > sizeof(recording.data)) { call_host(op); return; }
    if (recording.count == 64 || n > sizeof(recording.data) - recording.bytes) {
        transfer(recording.data, recording.bytes, true);
        finish_recording();
    }
    uint8_t *p = recording.data + recording.bytes;
    memcpy(p, header, sizeof(header));
    memcpy(p + sizeof(header), outgoing.data, outgoing.len);
    recording.bytes += n;
    ++rpc_sequence;
    ++recording.count;
    outgoing.len = 0;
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
/* Conservative until an ordinary allocation has known, read-only bindings.
 * Keep writes sticky even after destruction (aliased ranges and late waits). */
struct access_info { bool explicit_sync, tracked, bound, may_write, source_only, readback, flushed; };
static struct access_info access_map[MAX_OBJECTS];
static uint32_t noncoherent[MAX_OBJECTS];
static struct { uintptr_t id; uint32_t bits; } extension_cache;
/* Mesa 22 Zink chooses the first cached type for staging buffers. With
 * persistent suballocations that can leave stale bytes in a noncoherent
 * mapping after a fence. Restrict the earlier type to device use only if
 * the same heap also provides a coherent cached mapping. Never advertise
 * coherence on the original type or change native Vulkan applications. */
static void prefer_coherent(VkPhysicalDeviceMemoryProperties *props) {
    const char *driver = getenv("MESA_LOADER_DRIVER_OVERRIDE");
    if (!driver || strcmp(driver, "zink")) return;
    const VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    for (uint32_t i=0; i<props->memoryTypeCount; ++i) {
        VkMemoryType *m = props->memoryTypes+i;
        if (m->propertyFlags != cached) continue;
        for (uint32_t j=i+1; j<props->memoryTypeCount; ++j) {
            VkMemoryType t = props->memoryTypes[j];
            if (t.heapIndex == m->heapIndex && t.propertyFlags == (cached | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                m->propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                break;
            }
        }
    }
}
static void track_allocation(VkDevice d, VkDeviceMemory memory, uint32_t index, bool address) {
    if (!memory || (uintptr_t)memory >= MAX_OBJECTS || index >= VK_MAX_MEMORY_TYPES) fail();
    access_map[(uintptr_t)memory] = (struct access_info){.tracked=!address,
        .explicit_sync=!!(noncoherent[(VK_LOADER_DATA *)d-handles] & (1u << index))};
}
static void track_binding(uintptr_t mem, uintptr_t resource) {
    if (!mem || mem >= MAX_OBJECTS || resource >= MAX_OBJECTS) fail();
    // Dedicated transfer destinations are frequently read immediately
    // after a fence even on noncoherent heaps. Keep the compatibility copy
    // bounded to unaliased readback allocations, never upload implicitly.
    access_map[mem].readback = !access_map[mem].bound && access_map[resource].readback;
    access_map[mem].bound = true;
    access_map[mem].may_write |= !access_map[resource].source_only;
}
static void output_objects(void *p, size_t count, unsigned type, bool dispatchable) {
    (void)type;
    for (size_t i=0; i<count; i++) {
        uintptr_t id;
        output(&id, 8);
        bool fresh = (id & UML_FRESH_HANDLE) != 0;
        if (fresh) {
            if (type != T_VkPhysicalDevice && type != T_VkQueue) fail();
            id &= ~UML_FRESH_HANDLE;
        }
        if (id >= MAX_OBJECTS) fail();
        /* Reuse can change type, including dispatchable vs. plain. Drop
         * both representations before publishing a replacement object. */
        if (id && (fresh || (type != T_VkPhysicalDevice && type != T_VkQueue))) {
            access_map[id] = (struct access_info){0};
            if (extension_cache.id == id) extension_cache.id = 0;
            clear_private(id);
            clear_private((uintptr_t)(handles + id));
        }
        if (id && dispatchable) {
            /* A recycled index may hold the dispatch pointer of a previous
             * device. Only repeated queue and GPU queries retain identity. */
            if (fresh || (type != T_VkPhysicalDevice && type != T_VkQueue) || !handles[id].loaderMagic)
                set_loader_magic_value(handles + id);
            id = (uintptr_t)(handles + id);
        }
        memcpy((uint8_t *)p + 8*i, &id, 8);
    }
}
/* Keep a snapshot to avoid writing stale host-visible bytes back after GPU
 * work. This experimental path targets serial, explicitly synchronized jobs. */
struct mapping {
    struct mapping_request r;
    uint8_t *data, *last, *allocation;
    size_t mapped_bytes;
    uint64_t base;
    bool delta;
    struct mapping *next;
};
static struct mapping *maps;
static bool use_delta, use_spans, resources;
static uint64_t uploaded, downloaded, encode_ns;
static bool profile_maps;
static struct map_profile map_stats;
static uint64_t map_clock(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static uint32_t extension_bits(VkPhysicalDevice gpu) {
    struct query_request q = {.id = object_id((uintptr_t)gpu, true), .type = QUERY_EXTENSIONS};
    if (q.id && extension_cache.id == q.id) return extension_cache.bits;
    input(&q, sizeof(q));
    call_host(QUERY_11);
    uint32_t bits;
    output(&bits, sizeof(bits));
    extension_cache.id = q.id;
    extension_cache.bits = bits;
    return bits;
}
static uint32_t probe_mapping(VkPhysicalDevice gpu) {
    uint32_t bits=extension_bits(gpu);
    if (!resources && (bits & UML_RESOURCE_BIT)) {
        call_host(ENABLE_REUSE);
        check_end();
        resources = true;
    }
    recording.enabled = !getenv("UML_VK_SERIAL_CMDS");
    profile_maps = getenv("UML_VK_MAP_PROFILE") != NULL;
    use_delta = (bits & UML_MAP_DELTA_BIT) && (bits & UML_MAP_RANGE_BIT) && !getenv("UML_VK_LEGACY_MAP");
    use_spans = use_delta && (bits & UML_MAP_SPANS_BIT) && !getenv("UML_VK_PAGE_DELTA");
    return bits;
}
static void sync_delta(struct mapping *m, uint64_t offset, uint64_t bytes, bool upload) {
    struct mapping_request r = m->r;
    while (bytes) {
        r.offset = offset;
        r.size = bytes < UML_MAP_CHUNK ? bytes : UML_MAP_CHUNK;
        input(&r, sizeof(r));
        if (upload) {
            bool dirty;
            if (profile_maps) {
                uint64_t start = map_clock();
                dirty = put_profiled(m->data + offset, m->last + offset, r.size, use_spans, &map_stats);
                encode_ns += map_clock() - start;
            } else dirty = put_changes(m->data + offset, m->last + offset, r.size, use_spans);
            if (dirty) {
                uploaded += outgoing.len - sizeof(r);
                record_command(use_spans ? UPLOAD_SPANS : UPLOAD_DELTA);
            } else outgoing.len = 0;
        } else {
            call_host(use_spans ? DOWNLOAD_SPANS : DOWNLOAD_DELTA);
            downloaded += incoming.len;
            get_changes(m->data + offset, m->last + offset, r.size, use_spans);
        }
        check_end();
        bytes -= r.size;
        offset += r.size;
    }
}
static void sync_one(struct mapping *m, bool upload) {
    if (m->delta) { sync_delta(m, 0, m->r.size, upload); return; }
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
/* A tail fence has no guest-visible memory operations. Skip its redundant
 * upload/download scans. Other threads and the final idle call still sync. */
static _Thread_local bool internal_tail;
enum { DOWNLOAD_BATCH = 16 };
struct download_batch {
    struct map_packet { uint32_t op, bytes; struct mapping_request range; } requests[DOWNLOAD_BATCH];
    struct mapping *targets[DOWNLOAD_BATCH];
    size_t count;
};
_Static_assert(sizeof(struct map_packet) == 8 + sizeof(struct mapping_request), "download framing");
static void flush_downloads(struct download_batch *batch) {
    if (!batch->count) return;
    check_end();
    if (outgoing.len) fail();
    send_packet(recording.data, recording.bytes, batch->requests,
                batch->count * sizeof(*batch->requests), NULL, 0);
    finish_recording();
    for (size_t index = 0; index < batch->count; ++index) {
        struct mapping *map = batch->targets[index];
        struct mapping_request range = batch->requests[index].range;
        receive_packet();
        downloaded += incoming.len;
        get_changes(map->data + range.offset, map->last + range.offset, range.size, use_spans);
        check_end();
    }
    batch->count = 0;
}
static void sync_mappings(VkDevice device, bool upload) {
    if (internal_tail) return;
    uintptr_t id = object_id((uintptr_t)device, true);
    struct download_batch batch;
    batch.count = 0;
    for (struct mapping *m=maps; m; m=m->next)
        if (m->r.device == id) {
            struct access_info a = access_map[m->r.memory];
            if (a.explicit_sync && (upload || !a.readback || !a.tracked)) continue;
            if (!upload && a.tracked && a.bound && !a.may_write) continue;
            if (upload || !m->delta || !recording.enabled) {
                flush_downloads(&batch);
                sync_one(m, upload);
                continue;
            }
            for (uint64_t offset = 0; offset < m->r.size; offset += UML_MAP_CHUNK) {
                struct mapping_request range = m->r;
                range.offset = offset;
                range.size -= offset;
                if (range.size > UML_MAP_CHUNK) range.size = UML_MAP_CHUNK;
                batch.targets[batch.count] = m;
                batch.requests[batch.count++] = (struct map_packet){
                    use_spans ? DOWNLOAD_SPANS : DOWNLOAD_DELTA, sizeof(range), range};
                if (batch.count == DOWNLOAD_BATCH) flush_downloads(&batch);
            }
        }
    flush_downloads(&batch);
}
static void sync_counter(VkDevice device, VkSemaphore semaphore, uint64_t value) {
    static VkSemaphore last;
    static uint64_t counter, sequence;
    if (internal_tail) return;
    if (last != semaphore || counter != value || sequence + 1 != rpc_sequence)
        sync_mappings(device, false);
    last = semaphore;
    counter = value;
    sequence = rpc_sequence;
}
static void sync_explicit(struct mapping *m, uint64_t pos, uint64_t size, bool upload) {
    struct mapping_request r = m->r;
    while (size) {
        r.offset = pos;
        r.size = size < UML_MAP_CHUNK ? size : UML_MAP_CHUNK;
        if (upload) {
            access_map[m->r.memory].flushed = true;
            uint32_t op = m->delta ? UPLOAD_RANGE : UPLOAD;
            if (r.size + sizeof(r) + 8 > sizeof(recording.data)) {
                check_end();
                if (outgoing.len) fail();
                struct map_packet header = {op, sizeof(r) + r.size, r};
                ++rpc_sequence;
                send_packet(recording.data, recording.bytes, &header, sizeof(header), m->data + pos, r.size);
                finish_recording();
                receive_packet();
            } else {
                input(&r, sizeof(r));
                input(m->data + pos, r.size);
                record_command(op);
            }
            check_end();
            if (m->last) memcpy(m->last + pos, m->data + pos, r.size);
            uploaded += r.size;
        } else {
            input(&r, sizeof(r));
            call_host(m->delta ? DOWNLOAD_RANGE : DOWNLOAD);
            if (m->last) get_range(m->data + pos, m->last + pos, r.size);
            else { output(m->data + pos, r.size); check_end(); }
            downloaded += r.size;
        }
        size -= r.size;
        pos += r.size;
    }
}
static void sync_ranges(VkDevice device, const VkMappedMemoryRange *ranges, uint32_t count, bool upload) {
    for (uint32_t i = 0; i < count; ++i) {
        const VkMappedMemoryRange *r = &ranges[i];
        struct mapping *m = maps;
        while (m && m->r.memory != (uintptr_t)r->memory) m = m->next;
        if (!m || m->r.device != object_id((uintptr_t)device, true) || r->offset < m->base) fail();
        uint64_t pos = r->offset - m->base;
        if (pos >= m->r.size) fail();
        uint64_t n = r->size == VK_WHOLE_SIZE ? m->r.size - pos : r->size;
        if (!n || n > m->r.size - pos) fail();
        if (access_map[m->r.memory].explicit_sync) sync_explicit(m, pos, n, upload);
        else if (m->delta) sync_delta(m, pos, n, upload);
        else sync_one(m, upload);
    }
}
static bool allocate_mapping(struct mapping *mapping, size_t size, size_t pad, bool explicit_only) {
    size_t bytes = size * (explicit_only ? 1 : 2) + pad;
    if (size < 65536) return !posix_memalign((void **)&mapping->allocation, 65536, bytes);
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    size_t span = (bytes + page - 1) & ~(page - 1);
    void *raw = mmap(NULL, span + 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) return false;
    size_t prefix = (-(uintptr_t)raw) & 65535;
    mapping->allocation = (uint8_t *)raw + prefix;
    mapping->mapped_bytes = span;
    if (prefix) munmap(raw, prefix);
    munmap(mapping->allocation + span, 65536 - prefix);
    return true;
}
static void release_mapping(struct mapping *mapping) {
    if (mapping->mapped_bytes) munmap(mapping->allocation, mapping->mapped_bytes);
    else free(mapping->allocation);
}
static void drop_map(VkDeviceMemory memory) {
    for (struct mapping **link=&maps; *link; link=&(*link)->next) {
        struct mapping *m = *link;
        if (m->r.memory != (uintptr_t)memory) continue;
        if (!access_map[m->r.memory].explicit_sync) sync_one(m, true);
        input(&m->r, sizeof(m->r));
        call_host(UNMAP);
        *link = m->next;
        release_mapping(m);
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
    call_host(use_delta ? MAP_DELTA : MAP);
    VkResult status;
    output(&status, sizeof(status));
    if (status == VK_SUCCESS) {
        output(&r.size, 8);
        if (!r.size || r.size > (use_delta ? UML_MAP_LIMIT : MAX_MAPPING)) fail();
        struct mapping *m = calloc(1, sizeof(*m));
        /* The pointer minus the mapping offset must remain aligned. */
        uint64_t pad = offset % 65536;
        struct access_info access = access_map[r.memory];
        bool explicit_only = use_delta && access.explicit_sync && access.bound && !access.readback && !access.flushed;
        if (!m || !allocate_mapping(m, r.size, pad, explicit_only)) {
            free(m);
            if (!use_delta) pull(r.size);
            r.offset = 0;
            input(&r, sizeof(r));
            call_host(UNMAP);
            end_call();
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        m->data = m->allocation + pad;
        r.offset = 0;
        m->r = r;
        m->last = explicit_only ? NULL : m->data + r.size;
        m->base = offset;
        m->delta = use_delta;
        m->next = maps;
        maps = m;
        if (m->delta) {
            if (!m->mapped_bytes) memset(m->data, 0, r.size * (explicit_only ? 1 : 2));
            if (!explicit_only) sync_one(m, false);
        } else {
            output(m->data, r.size);
            memcpy(m->last, m->data, r.size);
        }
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
/* vulkaninfo and Mesa routinely exceed 32 feature/property structures. */
#define UML_MAX_CHAIN 256
static uint32_t guest_api(void);
static bool resolve_api, interop_api;
static bool desktop_api, maintenance2_api;
static struct desktop_caps desktop_caps(uint64_t id) {
    struct desktop_caps caps = {0};
    if (desktop_api) {
        struct query_request q = {.id=id,.type=QUERY_DESKTOP};
        input(&q,sizeof(q));
        call_host(QUERY_11);
        output(&caps,sizeof(caps));
    }
    return caps;
}
static VkResult wrap_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice gpu, const char *layer, uint32_t *n, VkExtensionProperties *p) {
    if (layer) return VK_ERROR_LAYER_NOT_PRESENT;
    BEGIN_CALL(VK_ERROR_DEVICE_LOST);
    uint32_t bits=extension_bits(gpu);
    const uint32_t gl = desktop_caps(object_id((uintptr_t)gpu,true)).extensions;
    end_call();
    static const VkExtensionProperties base[] = {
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
    unsigned count = sizeof(base)/sizeof(*base);
    VkExtensionProperties props[sizeof(base)/sizeof(*base) + 32];
    memcpy(props,base,sizeof(base));
#define ADD_GL_EXT(bit, name) if (gl & (bit)) props[count++] = (VkExtensionProperties){ \
        VK_EXT_##name##_EXTENSION_NAME, VK_EXT_##name##_SPEC_VERSION}
    ADD_GL_EXT(GL_XFB,TRANSFORM_FEEDBACK);
    ADD_GL_EXT(GL_COND,CONDITIONAL_RENDERING);
    ADD_GL_EXT(GL_CLIP,DEPTH_CLIP_ENABLE);
    ADD_GL_EXT(GL_BORDER,CUSTOM_BORDER_COLOR);
    ADD_GL_EXT(GL_LINES,LINE_RASTERIZATION);
    ADD_GL_EXT(GL_DIVISOR,VERTEX_ATTRIBUTE_DIVISOR);
#undef ADD_GL_EXT
    if (gl & GL_MIRROR) props[count++] = (VkExtensionProperties){
        VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME, VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_SPEC_VERSION};
    if (gl & GL_INDIRECT) props[count++] = (VkExtensionProperties){
        VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME, VK_KHR_DRAW_INDIRECT_COUNT_SPEC_VERSION};
    if (maintenance2_api) props[count++] = (VkExtensionProperties){
        VK_KHR_MAINTENANCE_2_EXTENSION_NAME, VK_KHR_MAINTENANCE_2_SPEC_VERSION};
    if (desktop_api) props[count++] = (VkExtensionProperties){
        VK_KHR_IMAGELESS_FRAMEBUFFER_EXTENSION_NAME, VK_KHR_IMAGELESS_FRAMEBUFFER_SPEC_VERSION};
    if (interop_api) {
        props[count++] = (VkExtensionProperties){VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, VK_KHR_SYNCHRONIZATION_2_SPEC_VERSION};
        props[count++] = (VkExtensionProperties){VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, VK_KHR_TIMELINE_SEMAPHORE_SPEC_VERSION};
        props[count++] = (VkExtensionProperties){VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_EXTENSION_NAME, VK_KHR_SEPARATE_DEPTH_STENCIL_LAYOUTS_SPEC_VERSION};
        if (bits & UML_VIEWPORT_EXT) props[count++] = (VkExtensionProperties){
            VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME,VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_SPEC_VERSION};
    }
    if (interop_api && (bits & UML_UNUSED_EXT)) props[count++] = (VkExtensionProperties){
        VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME, VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_SPEC_VERSION};
    if (interop_api && (bits & UML_NESTED_EXT)) props[count++] = (VkExtensionProperties){
        VK_EXT_NESTED_COMMAND_BUFFER_EXTENSION_NAME, VK_EXT_NESTED_COMMAND_BUFFER_SPEC_VERSION};
    if (interop_api && (bits & UML_INLINE_EXT)) props[count++] = (VkExtensionProperties){
        VK_EXT_INLINE_UNIFORM_BLOCK_EXTENSION_NAME, VK_EXT_INLINE_UNIFORM_BLOCK_SPEC_VERSION};
    if (bits & UML_REPLICATED_EXT) props[count++] = (VkExtensionProperties){
        VK_EXT_SHADER_REPLICATED_COMPOSITES_EXTENSION_NAME, VK_EXT_SHADER_REPLICATED_COMPOSITES_SPEC_VERSION};
    if (guest_api() >= VK_API_VERSION_1_4) props[count++] = (VkExtensionProperties){
        VK_EXT_PRIVATE_DATA_EXTENSION_NAME, VK_EXT_PRIVATE_DATA_SPEC_VERSION};
    if (resolve_api) {
        props[count++] = (VkExtensionProperties){VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME, VK_KHR_DEPTH_STENCIL_RESOLVE_SPEC_VERSION};
        props[count++] = (VkExtensionProperties){VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, VK_KHR_CREATE_RENDERPASS_2_SPEC_VERSION};
        props[count++] = (VkExtensionProperties){VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_KHR_DYNAMIC_RENDERING_SPEC_VERSION};
        props[count++] = (VkExtensionProperties){VK_KHR_MAINTENANCE_5_EXTENSION_NAME, VK_KHR_MAINTENANCE_5_SPEC_VERSION};
    }
    if (interop_api && (bits & UML_EXT_FENCE)) props[count++] = (VkExtensionProperties){
        VK_KHR_EXTERNAL_FENCE_FD_EXTENSION_NAME, VK_KHR_EXTERNAL_FENCE_FD_SPEC_VERSION};
    if (bits & UML_EXT_SEMAPHORE) props[count++] = (VkExtensionProperties){
        VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_FD_SPEC_VERSION};
    if (bits & UML_EXT_MEMORY) props[count++] = (VkExtensionProperties){
        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_FD_SPEC_VERSION};
    if (guest_api() >= VK_API_VERSION_1_4) props[count++] = (VkExtensionProperties){
        VK_KHR_FORMAT_FEATURE_FLAGS_2_EXTENSION_NAME, VK_KHR_FORMAT_FEATURE_FLAGS_2_SPEC_VERSION};
    if (bits & FORMAT_LIST) props[count++] = (VkExtensionProperties){VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME, VK_KHR_IMAGE_FORMAT_LIST_SPEC_VERSION};
    if (bits & PROVOKING) props[count++] = (VkExtensionProperties){VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, VK_EXT_PROVOKING_VERTEX_SPEC_VERSION};
    return enumerate(n, p, props, count, sizeof(*p));
}
// Each live device has its own dispatch wrapper. Reset metadata on allocation.
struct wsi_device { VkPhysicalDevice gpu; uint32_t family, first_queue; bool timeline; };
static struct wsi_device devices[MAX_OBJECTS];
struct wsi_queue { VkDevice device; uint32_t family, index; };
static struct wsi_queue queues[MAX_OBJECTS];
static uint32_t next_queue[MAX_OBJECTS];
static void wsi_register(VkDevice device, VkPhysicalDevice gpu, uint32_t family, bool timeline) {
    devices[(VK_LOADER_DATA *)device - handles] = (struct wsi_device){.gpu=gpu,.family=family,.timeline=timeline};
}
/* Called under the connection lock. Repeated queries preserve queue identity.
 * Reset the head when a device ID is recycled; old links are unreachable. */
static void register_queue(VkQueue queue, VkDevice device, uint32_t family, uint32_t index) {
    struct wsi_device *d = &devices[(VK_LOADER_DATA *)device - handles];
    uint32_t id = (VK_LOADER_DATA *)queue - handles;
    for (uint32_t i=d->first_queue; i; i=next_queue[i]) if (i==id) return;
    queues[id] = (struct wsi_queue){device,family,index};
    next_queue[id] = d->first_queue;
    d->first_queue = id;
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
struct proc_scope { const char *name; uint32_t version, extension; };
#include "scopes.inc"
static uint32_t app_api[MAX_OBJECTS];
static bool secondary_command[MAX_OBJECTS];
static struct device_dispatch { uint32_t limit, enabled; } dispatch_info[MAX_OBJECTS];
static void register_dispatch(VkDevice device, VkPhysicalDevice gpu, const VkDeviceCreateInfo *ci, bool maintenance5) {
    struct device_dispatch d = {.limit=maintenance5 ? app_api[(VK_LOADER_DATA *)gpu-handles] : UINT32_MAX};
    for (uint32_t i=0; i<ci->enabledExtensionCount; ++i)
        for (size_t j=0; j<sizeof(device_extensions)/sizeof(*device_extensions); ++j)
            if (!strcmp(ci->ppEnabledExtensionNames[i],device_extensions[j])) d.enabled |= 1u<<j;
    dispatch_info[(VK_LOADER_DATA *)device-handles] = d;
}
static const struct proc_scope *proc_scope(const char *name) {
    size_t lo=0, hi=sizeof(proc_scopes)/sizeof(*proc_scopes);
    while (lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        int order = strcmp(name,proc_scopes[mid].name);
        if (!order) return proc_scopes+mid;
        if (order<0) hi=mid;
        else lo=mid+1;
    }
    return NULL;
}
static PFN_vkVoidFunction wrap_vkGetDeviceProcAddr(VkDevice device, const char *name) {
    const struct proc_scope *s = proc_scope(name);
    if (!device || !s) return NULL;
    struct device_dispatch d = dispatch_info[(VK_LOADER_DATA *)device-handles];
    if ((s->version && s->version<=d.limit) || (s->extension & d.enabled)) return lookup(name);
    return NULL;
}
static PFN_vkVoidFunction wrap_vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    (void)instance;
    return lookup(name);
}
#define ENTRY(fn) if (!strcmp(name, #fn)) return (PFN_vkVoidFunction)wrap_##fn
static uint32_t wsi_family(VkPhysicalDevice gpu, const VkDeviceCreateInfo *info);
static uint32_t device_features(VkDeviceCreateInfo *ci);
static bool addresses_supported(VkPhysicalDevice gpu, const struct feature14 *requested);
static VkResult allocate_chain(VkDevice device, const VkMemoryAllocateInfo *info, VkDeviceMemory *out);
static void send_conversion(const void *next) {
    const VkBaseInStructure *p = next;
    for (int i = 0; p && i < UML_MAX_CHAIN; ++i, p = p->pNext) {
        if (p->sType == VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO) {
            const VkSamplerYcbcrConversionInfo *info = (const void *)p;
            input(&info->conversion, 8);
            return;
        }
    }
}
static const void *find_next(const void *chain, VkStructureType type) {
    const VkBaseInStructure *p = chain;
    for (int i = 0; p && i < UML_MAX_CHAIN; ++i, p = p->pNext) if (p->sType == type) return p;
    return NULL;
}
static struct desktop_request desktop_request(const VkDeviceCreateInfo *ci) {
    struct desktop_request req = {0};
    if (!desktop_api) return req;
    for (uint32_t i=0; i<ci->enabledExtensionCount; ++i) {
        const char *name = ci->ppEnabledExtensionNames[i];
        if (!strcmp(name,VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME)) req.extensions |= GL_MIRROR;
        if (!strcmp(name,VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) req.extensions |= GL_INDIRECT;
        if (!strcmp(name,VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME)) req.extensions |= GL_XFB;
        if (!strcmp(name,VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME)) req.extensions |= GL_COND;
        if (!strcmp(name,VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME)) req.extensions |= GL_CLIP;
        if (!strcmp(name,VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME)) req.extensions |= GL_BORDER;
    }
    const VkPhysicalDeviceTransformFeedbackFeaturesEXT *xfb = find_next(ci->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT);
    const VkPhysicalDeviceConditionalRenderingFeaturesEXT *cond = find_next(ci->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT);
    const VkPhysicalDeviceDepthClipEnableFeaturesEXT *clip = find_next(ci->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT);
    const VkPhysicalDeviceCustomBorderColorFeaturesEXT *border = find_next(ci->pNext,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT);
    req.feedback = xfb && xfb->transformFeedback;
    if (maintenance2_api && xfb && xfb->geometryStreams) req.extensions |= GL_STREAMS;
    req.conditional = cond && cond->conditionalRendering;
    req.clip = clip && clip->depthClipEnable;
    req.border = border && border->customBorderColors;
    req.untyped = border && border->customBorderColorWithoutFormat;
    return req;
}
static void send_border(const void *chain) {
    if (!desktop_api) return;
    const VkSamplerCustomBorderColorCreateInfoEXT *color = find_next(chain,VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT);
    if (present(color != NULL)) {
        input(&color->customBorderColor,sizeof(color->customBorderColor));
        input(&color->format,4);
    }
}
/* Preserve the original pointer-free wire format when no attachment chain
 * is present. The ordinary pAttachments is ignored for imageless creation. */
static void send_framebuffer(const VkFramebufferCreateInfo *ci) {
    if (!(ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT)) return;
    if (!desktop_api) fail();
    const VkFramebufferAttachmentsCreateInfo *list = find_next(ci->pNext,
        VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO);
    if (ci->attachmentCount && (!list || list->attachmentImageInfoCount != ci->attachmentCount ||
        !list->pAttachmentImageInfos || ci->attachmentCount > MAX_OBJECTS)) fail();
    for (uint32_t i=0; i<ci->attachmentCount; ++i) {
        const VkFramebufferAttachmentImageInfo *a = list->pAttachmentImageInfos+i;
        uint32_t fields[] = {a->flags,a->usage,a->width,a->height,a->layerCount,a->viewFormatCount};
        input(fields,sizeof(fields));
        if (a->viewFormatCount) input(a->pViewFormats,checked_size(a->viewFormatCount,sizeof(VkFormat)));
    }
}
static void send_begin_views(const void *chain) {
    const VkRenderPassAttachmentBeginInfo *views = find_next(chain,VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO);
    if (!views || !views->attachmentCount) return;
    if (!desktop_api || views->attachmentCount > MAX_OBJECTS || !views->pAttachments) fail();
    input(&views->attachmentCount,4);
    input(views->pAttachments,checked_size(views->attachmentCount,sizeof(VkImageView)));
}
static void send_formats(const void *chain) {
    const VkImageFormatListCreateInfo *list = find_next(chain, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
    if (!list || !list->viewFormatCount) return;
    input(&list->viewFormatCount, 4);
    input(list->pViewFormats, checked_size(list->viewFormatCount, sizeof(VkFormat)));
}
/* Preserve optional depth/stencil resolves without sending any pointers.
 * Only subpasses with a resolve chain append records to the existing call. */
static void send_stencil_reference(const VkAttachmentReference2 *ref, uint32_t kind, uint32_t i, uint32_t j) {
    if (!ref || !interop_api) return;
    const VkAttachmentReferenceStencilLayout *layout = find_next(ref->pNext,VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT);
    if (!layout) return;
    input(&kind,4);
    input(&i,4);
    input(&j,4);
    input(&layout->stencilLayout,4);
}
static void send_resolves(const VkRenderPassCreateInfo2 *ci) {
    if (interop_api) for (uint32_t i=0; i<ci->attachmentCount; ++i) {
        const VkAttachmentDescriptionStencilLayout *desc = find_next(ci->pAttachments[i].pNext,
            VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT);
        if (!desc) continue;
        input(&(uint32_t){STENCIL_DESCRIPTION},4);
        input(&i,4);
        input(&desc->stencilInitialLayout,4);
        input(&desc->stencilFinalLayout,4);
    }
    for (uint32_t i=0; i<ci->subpassCount; ++i) {
        const VkSubpassDescription2 *sub = ci->pSubpasses+i;
        send_stencil_reference(sub->pDepthStencilAttachment,STENCIL_DEPTH,i,0);
        for (uint32_t j=0; j<sub->inputAttachmentCount; ++j)
            send_stencil_reference(sub->pInputAttachments+j,STENCIL_INPUT,i,j);
        const VkSubpassDescriptionDepthStencilResolve *resolve = find_next(ci->pSubpasses[i].pNext,
            VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE);
        if (!resolve) continue;
        input(&i,4);
        input(&resolve->depthResolveMode,4);
        input(&resolve->stencilResolveMode,4);
        const VkAttachmentReference2 *ref = resolve->pDepthStencilResolveAttachment;
        if (present(ref != NULL)) {
            input(&ref->attachment,4);
            input(&ref->layout,4);
            input(&ref->aspectMask,4);
            send_stencil_reference(ref,STENCIL_RESOLVE,i,0);
        }
    }
}
static void send_view_usage(const void *chain) {
    if (!maintenance2_api) return;
    const VkImageViewUsageCreateInfo *usage = find_next(chain, VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO);
    if (present(usage != NULL)) input(&usage->usage, sizeof(usage->usage));
}
static void send_multiview(const void *chain) {
    if (maintenance2_api) {
        const VkRenderPassInputAttachmentAspectCreateInfo *aspects = find_next(chain,
            VK_STRUCTURE_TYPE_RENDER_PASS_INPUT_ATTACHMENT_ASPECT_CREATE_INFO);
        if (present(aspects && aspects->aspectReferenceCount)) {
            if (!aspects->pAspectReferences || aspects->aspectReferenceCount > MAX_OBJECTS) fail();
            input(&aspects->aspectReferenceCount,4);
            input(aspects->pAspectReferences, checked_size(aspects->aspectReferenceCount, sizeof(VkInputAttachmentAspectReference)));
        }
    }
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
        if (!desktop_api) {
            if (pv) { input(&i, 4); input(&pv->provokingVertexMode, 4); }
            continue;
        }
        const VkPipelineRasterizationDepthClipStateCreateInfoEXT *clip = r ? find_next(r->pNext,
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT) : NULL;
        const VkPipelineRasterizationLineStateCreateInfo *line = r ? find_next(r->pNext,
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO) : NULL;
        if (present(pv != NULL)) input(&pv->provokingVertexMode,4);
        if (present(clip != NULL)) input(&clip->depthClipEnable,4);
        if (present(line != NULL)) {
            uint32_t state[] = {line->lineRasterizationMode,line->stippledLineEnable,line->lineStippleFactor,line->lineStipplePattern};
            input(state,sizeof(state));
        }
        if (maintenance2_api) {
            const VkPipelineRasterizationStateStreamCreateInfoEXT *stream_info = r ? find_next(r->pNext,
                VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_STREAM_CREATE_INFO_EXT) : NULL;
            if (present(stream_info != NULL)) input(&stream_info->rasterizationStream,4);
            /* pTessellationState may be undefined on non-tessellated draws. */
            bool tess = false;
            for (uint32_t j=0; j<ci[i].stageCount; ++j)
                tess |= !!(ci[i].pStages[j].stage & (VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT));
            const VkPipelineTessellationStateCreateInfo *ts = tess ? ci[i].pTessellationState : NULL;
            const VkPipelineTessellationDomainOriginStateCreateInfo *origin = ts ? find_next(ts->pNext,
                VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_DOMAIN_ORIGIN_STATE_CREATE_INFO) : NULL;
            if (present(origin != NULL)) input(&origin->domainOrigin,4);
        }
        const VkPipelineVertexInputStateCreateInfo *vi = ci[i].pVertexInputState;
        const VkPipelineVertexInputDivisorStateCreateInfo *div = vi ? find_next(vi->pNext,
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO) : NULL;
        if (present(div && div->vertexBindingDivisorCount)) {
            input(&div->vertexBindingDivisorCount,4);
            input(div->pVertexBindingDivisors,checked_size(div->vertexBindingDivisorCount,sizeof(*div->pVertexBindingDivisors)));
        }
    }
}
#include "client14.h"
#include "external-client.h"
#include "fence-client.h"
#include "host-copy.h"
#include "image-client.h"
#include "client.inc"
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name) {
    return wrap_vkGetInstanceProcAddr(instance, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance instance, const char *name) {
    (void)instance;
    const struct proc_scope *s = proc_scope(name);
    return s && !s->version && !s->extension ? lookup(name) : NULL;
}
VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *version) {
    if (*version < 2) return VK_ERROR_INCOMPATIBLE_DRIVER;
    if (*version > 5) *version = 5;
    return VK_SUCCESS;
}
__attribute__((destructor)) static void disconnect_renderer(void) {
    if (getenv("UML_VK_COMMAND_STATS"))
        fprintf(stderr, "uml-vk recorded=%llu batches=%llu\n",
                (unsigned long long)recording.sent, (unsigned long long)recording.batches);
    if (profile_maps)
        fprintf(stderr, "uml-vk upload pages=%llu changed=%llu span=%llu central_gaps=%llu profiled_ns=%llu\n",
                (unsigned long long)map_stats.pages, (unsigned long long)map_stats.changed,
                (unsigned long long)map_stats.span, (unsigned long long)map_stats.gaps, (unsigned long long)encode_ns);
    if (getenv("UML_VK_MAP_STATS"))
        fprintf(stderr, "uml-vk delta=%d upload=%llu download=%llu\n", use_delta,
                (unsigned long long)uploaded, (unsigned long long)downloaded);
    if (stream >= 0) close(stream);
    while (maps) {
        struct mapping *m = maps;
        maps = m->next;
        release_mapping(m);
        free(m);
    }
}
