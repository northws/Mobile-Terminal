#pragma once
#include "protocol.h"
#include "objects.inc"
#include <vulkan/vulkan.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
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
static void transfer(void *ptr, size_t bytes, bool sending) {
    char *p = ptr;
    while (bytes) {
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
static void *push(const void *p, size_t n) {
    uint32_t pos = outgoing.len, aligned = (pos + 7u) & ~7u;
    if (n > MAX_PACKET - aligned) fail();
    memset(outgoing.data + pos, 0, aligned - pos);
    outgoing.len = aligned + n;
    return memcpy(outgoing.data + aligned, p, n);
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
