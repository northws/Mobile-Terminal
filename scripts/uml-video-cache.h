#pragma once
#include <android/hardware_buffer.h>
#include <stdint.h>
#include <string.h>
#include <dlfcn.h>

#define VIDEO_IDS 16u
struct video_packet {
    uint32_t crop[4];
    uint64_t id;
    uint32_t slot, present;
};
_Static_assert(sizeof(struct video_packet) == 32, "texture header");

struct video_registry {
    uint64_t ids[VIDEO_IDS];
    AHardwareBuffer *buffers[VIDEO_IDS];
};

static inline uint64_t video_buffer_id(AHardwareBuffer *buffer) {
    typedef int (*GetId)(const AHardwareBuffer *, uint64_t *);
    static _Thread_local GetId get_id;
    if (!get_id) get_id = (GetId)dlsym(RTLD_DEFAULT, "AHardwareBuffer_getId");
    uint64_t id = 0;
    return get_id && !get_id(buffer, &id) ? id : 0;
}

static inline void video_forget(struct video_registry *registry) {
    for (unsigned index = 0; index < VIDEO_IDS; ++index)
        if (registry->buffers[index]) AHardwareBuffer_release(registry->buffers[index]);
    memset(registry, 0, sizeof(*registry));
}

static inline AHardwareBuffer *video_receive(int fd, const struct video_packet *packet,
                                             struct video_registry *registry) {
    unsigned slot = packet->slot;
    if (slot >= VIDEO_IDS || packet->present > 1) return NULL;
    if (!packet->present)
        return packet->id && registry->ids[slot] == packet->id ? registry->buffers[slot] : NULL;
    AHardwareBuffer *buffer = NULL;
    if (AHardwareBuffer_recvHandleFromUnixSocket(fd, &buffer) || !buffer) return NULL;
    if (packet->id && video_buffer_id(buffer) != packet->id) {
        AHardwareBuffer_release(buffer);
        return NULL;
    }
    if (registry->buffers[slot]) AHardwareBuffer_release(registry->buffers[slot]);
    registry->ids[slot] = packet->id;
    return registry->buffers[slot] = buffer;
}
