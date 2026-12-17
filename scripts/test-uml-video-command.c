/* Exercise the actual private vtest dispatch with a fake texture importer. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static uint32_t packet[8], response, imports, replies, status;
static int read_packet(void *input, void *dst, int bytes) {
    (void)input;
    assert(bytes == 28 || bytes == 32);
    memcpy(dst, packet, bytes);
    return bytes;
}
struct source { int (*read)(void *, void *, int); };
struct vtest_context { int uml_present, context_initialized, out_fd; struct source *input; };
static struct vtest_context *vtest_get_current_context(void) {
    static struct source input = {read_packet};
    static struct vtest_context ctx = {1, 1, 3, &input};
    return &ctx;
}
static int vtest_block_write(int fd, const void *data, unsigned bytes) {
    assert(fd == 3 && bytes == sizeof(response));
    memcpy(&response, data, bytes);
    ++replies;
    return bytes;
}
static unsigned video_import(struct vtest_context *ctx, const uint32_t *q) {
    assert(ctx == vtest_get_current_context() && q[0] == 1);
    ++imports;
    return status;
}
#include "video-command.inc"

int main(void) {
    packet[1] = 0x554d4131u;
    assert(!vtest_uml_video(7) && response == packet[1] && replies == 1 && !imports);
    packet[0] = 1;
    packet[1] = packet[2] = 128;
    assert(vtest_uml_video(6) == -EINVAL && vtest_uml_video(8) == -EINVAL && !imports);
    packet[7] = 0x554d4131u;
    assert(!vtest_uml_video(8) && !vtest_uml_video(8) && imports == 2 && replies == 1);
    status = 3;
    assert(!vtest_uml_video(7) && response == status && replies == 2);
    pid_t child = fork();
    assert(child >= 0);
    if (!child) { vtest_uml_video(8); _exit(1); }
    int result;
    assert(waitpid(child, &result, 0) == child && WIFEXITED(result) && WEXITSTATUS(result) == 75);
    puts("PASS video capability probe, legacy ACK, ordered one-way imports and failed worker teardown");
}
