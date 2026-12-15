// Guest-side test of Android Vulkan compute over the existing private render stream.
#include "uml-vk.h"
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/random.h>
#include <unistd.h>

int main(void) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "/tmp/.virgl_test"};
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    uint32_t request[2 + UML_VK_COUNT] = {UML_VK_COUNT, UML_VK_COMPUTE};
    struct uml_vk_result reply;
    alarm(20);
    if (getrandom(request + 2, UML_VK_COUNT * 4, 0) != UML_VK_COUNT * 4 || fd < 0 ||
        connect(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
        send(fd, request, sizeof(request), MSG_NOSIGNAL) != sizeof(request) ||
        recv(fd, &reply, sizeof(reply), MSG_WAITALL) != sizeof(reply)) {
        fputs("Vulkan probe unavailable. Enable VirGL and use a matching APK.\n", stderr);
        return 1;
    }
    close(fd);
    reply.device[sizeof(reply.device)-1] = 0;
    if (reply.status || reply.vendor != 0x5143 || !strstr(reply.device, "Adreno")) {
        fprintf(stderr, "Android Vulkan check failed (step %u, vendor %#x)\n", reply.status, reply.vendor);
        return 1;
    }
    for (uint32_t i = 0; i < UML_VK_COUNT; ++i) {
        if (reply.items[i] != request[i+2] * 1664525u + 1013904223u + i) {
            fprintf(stderr, "Vulkan mismatch at index %u\n", i);
            return 1;
        }
    }
    printf("Android Vulkan %u.%u.%u / %s: %u compute results verified.\n",
           reply.api >> 22, (reply.api >> 12) & 1023, reply.api & 4095, reply.device, UML_VK_COUNT);
    puts("Fixed host probe. Use uml-gpu --vulkan uml-vk-dispatch for the guest ICD.");
    return 0;
}
