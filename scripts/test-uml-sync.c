/* Exercise the Android socket protocol on Linux. Only AHB handle delivery
 * is replaced by a one-byte stub. Both eventfds and SCM_RIGHTS are real. */
#include <assert.h>
#include <poll.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#define UML_TEST_ID
static uint64_t uml_frame_id(uint8_t *buffer) { return *buffer; }
#include "uml-send-frame.c"

static int receive_frame(int fd, bool fenced, uint8_t accept, uint8_t id, bool cached)
{
    uint32_t h[7];
    assert(recv(fd, h, sizeof(h), MSG_WAITALL) == sizeof(h));
    assert(h[0] == 42 && h[1] == 480 && h[2] == 320 && h[3] ==
           ((fenced ? 0x574c0006u : 0x574c0004u) | (cached ? 32u : id ? 16u : 0u)));
    uint64_t wire_id;
    if (id) assert(recv(fd, &wire_id, sizeof(wire_id), MSG_WAITALL) == sizeof(wire_id) && wire_id == id);
    uint8_t version;
    union { struct cmsghdr align; char bytes[CMSG_SPACE(2*sizeof(int))]; } buf;
    struct iovec iov = {&version, 1};
    struct msghdr msg = {.msg_iov=&iov, .msg_iovlen=1, .msg_control=buf.bytes, .msg_controllen=sizeof(buf)};
    assert(recvmsg(fd, &msg, MSG_CMSG_CLOEXEC) == 1 && version == 1 && !(msg.msg_flags & MSG_CTRUNC));
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    assert(c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS);
    size_t size = (1u + fenced)*sizeof(int);
    assert(c->cmsg_len == CMSG_LEN(size));
    int fds[2];
    memcpy(fds, CMSG_DATA(c), size);
    if (fenced) {
        eventfd_t value;
        assert(eventfd_read(fds[1], &value) == 0 && value == 123);
        close(fds[1]);
    }
    uint8_t data;
    if (!cached) assert(read(fd, &data, 1) == 1 && data == id);
    assert(write(fd, &accept, 1) == 1);
    return fds[0];
}
int main(void)
{
    alarm(10);
    struct sockaddr_un addr = {.sun_family=AF_UNIX};
    const char *path = getenv("UML_DISPLAY_SOCKET");
    assert(path && strlen(path) < sizeof(addr.sun_path));
    strcpy(addr.sun_path, path);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0), barrier[2];
    assert(!bind(listener, (struct sockaddr *)&addr, sizeof(addr)) && !listen(listener, 1) && !pipe(barrier));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        int fd = accept(listener, NULL, NULL);
        close(receive_frame(fd, true, 0, 7, false));
        int old = receive_frame(fd, false, 1, 7, false);
        int next = receive_frame(fd, true, 1, 7, true);
        // Late, out-of-order releases never alias each other's eventfd.
        assert(!eventfd_write(next, 1));
        close(next);
        for (int i = 8; i <= 15; ++i) close(receive_frame(fd, false, 1, i, false));
        close(receive_frame(fd, false, 1, 7, false)); /* evicted */
        assert(!eventfd_write(old, 1));
        close(old);
        close(fd);
        assert(write(barrier[1], "x", 1) == 1);
        fd = accept(listener, NULL, NULL);
        close(receive_frame(fd, true, 1, 7, false)); /* new connection */
        close(receive_frame(fd, false, 1, 0, false)); /* no getId */
        close(fd);
        _exit(0);
    }
    int retired = -1, old = -1;
    const uint8_t ids[] = {7, 7, 7, 8, 9, 10, 11, 12, 13, 14, 15, 7, 7, 0};
    for (unsigned i = 0; i < sizeof(ids); ++i) {
        AHardwareBuffer buffer = ids[i];
        uint32_t header[] = {42, 480, 320, 0x574c0000u, 2, 3, 4};
        int fence = (i == 0 || i == 2 || i == 12) ? eventfd(123, EFD_CLOEXEC) : -1;
        bool ok = uml_send_buffer(&buffer, header, sizeof(header), &retired, fence);
        if (fence >= 0) close(fence);
        if (i == 0) { assert(!ok && retired == -1); continue; }
        assert(ok && retired >= 0);
        if (i == 1) { old = retired; continue; }
        eventfd_t value;
        if (i == 2) {
            assert(eventfd_read(old, &value) && errno == EAGAIN);
            struct pollfd p = { .fd = retired, .events = POLLIN };
            assert(poll(&p, 1, 1000) == 1);
            assert(!eventfd_read(retired, &value) && value == 1);
        }
        if (i == 11) {
            char done;
            assert(read(barrier[0], &done, 1) == 1);
            assert(!eventfd_read(old, &value) && value == 1);
            close(old);
        }
        close(retired);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    return 0;
}
