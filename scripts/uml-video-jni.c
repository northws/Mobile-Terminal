/* Android-local only. Keep the acquired Image alive until the renderer has
 * finished sampling. No gralloc descriptor is exposed to the guest kernel. */
#include <android/hardware_buffer_jni.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <linux/sync_file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

JNIEXPORT jboolean JNICALL Java_dev_warpterminal_mobile_UmlVideoTextures_validFence(
    JNIEnv *env, jobject self, jint fd) {
    (void)env; (void)self;
    struct sync_file_info info = {0};
    return !ioctl(fd, SYNC_IOC_FILE_INFO, &info) && info.status >= 0;
}

/* Return an owned release FD, -1 for synchronous success, -2 on error. */
JNIEXPORT jint JNICALL Java_dev_warpterminal_mobile_UmlVideoTextures_exchange(
    JNIEnv *env, jobject self, jobject hardware, jint socket_fd, jbyteArray crop, jint acquire) {
    (void)self;
    unsigned char header[16];
    if ((*env)->GetArrayLength(env, crop) != 16) return -2;
    (*env)->GetByteArrayRegion(env, crop, 0, 16, (jbyte *)header);
    struct iovec bytes = {header, sizeof(header)};
    struct msghdr out = {.msg_iov=&bytes, .msg_iovlen=1};
    union { struct cmsghdr header; char data[CMSG_SPACE(sizeof(int))]; } rights = {0};
    if (acquire >= 0) {
        out.msg_control = rights.data;
        out.msg_controllen = sizeof(rights.data);
        struct cmsghdr *c = CMSG_FIRSTHDR(&out);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &acquire, sizeof(acquire));
    }
    if (sendmsg(socket_fd, &out, MSG_NOSIGNAL) != sizeof(header)) return -2;
    AHardwareBuffer *buffer = AHardwareBuffer_fromHardwareBuffer(env, hardware);
    if (!buffer || AHardwareBuffer_sendHandleToUnixSocket(buffer,socket_fd)) return -2;
    unsigned char status = 0;
    struct iovec iov = {&status,1};
    union { struct cmsghdr header; char data[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr msg = {.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.data,.msg_controllen=sizeof(control.data)};
    ssize_t n;
    do n = recvmsg(socket_fd,&msg,MSG_CMSG_CLOEXEC); while (n < 0 && errno == EINTR);
    if (n != 1) return -2;
    int received = -1;
    bool valid = !(msg.msg_flags & MSG_CTRUNC);
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg,c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS || c->cmsg_len < CMSG_LEN(sizeof(int))) {
            valid = false;
            continue;
        }
        const size_t size = c->cmsg_len - CMSG_LEN(0);
        if (size != sizeof(int) || received >= 0) valid = false;
        for (size_t offset = 0; offset + sizeof(int) <= size; offset += sizeof(int)) {
            int fd;
            memcpy(&fd, CMSG_DATA(c) + offset, sizeof(fd));
            if (received < 0) received = fd;
            else close(fd);
        }
    }
    if (received < 0) return valid && status == 1 ? -1 : -2;
    if (!valid || status != 2) { close(received); return -2; }
    return received;
}

JNIEXPORT jboolean JNICALL Java_dev_warpterminal_mobile_UmlVideoTextures_waitRelease(
    JNIEnv *env, jobject self, jint received) {
    (void)env; (void)self;
    struct pollfd fence = {.fd=received,.events=POLLIN};
    struct timespec now;
    int r = -1;
    if (!clock_gettime(CLOCK_MONOTONIC,&now)) {
        const int64_t deadline = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 + 4000;
        int timeout = 4000;
        while ((r = poll(&fence,1,timeout)) < 0 && errno == EINTR) {
            if (clock_gettime(CLOCK_MONOTONIC,&now)) break;
            int64_t left = deadline - (int64_t)now.tv_sec * 1000 - now.tv_nsec / 1000000;
            if (left <= 0) break;
            timeout = (int)left;
        }
    }
    struct sync_file_info info = {0};
    int queried = -1;
    if (r == 1 && (fence.revents & (POLLIN | POLLERR)))
        do queried = ioctl(fence.fd,SYNC_IOC_FILE_INFO,&info); while (queried < 0 && errno == EINTR);
    close(fence.fd);
    return !queried && info.status > 0;
}
