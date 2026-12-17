/* Android-local only. Keep the acquired Image alive until the renderer has
 * finished sampling. No gralloc descriptor is exposed to the guest kernel. */
#include <android/hardware_buffer_jni.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

JNIEXPORT jboolean JNICALL Java_dev_warpterminal_mobile_UmlVideoTextures_sendAndWait(
    JNIEnv *env, jobject self, jobject hardware, jint socket_fd) {
    (void)self;
    AHardwareBuffer *buffer = AHardwareBuffer_fromHardwareBuffer(env, hardware);
    if (!buffer || AHardwareBuffer_sendHandleToUnixSocket(buffer,socket_fd)) return JNI_FALSE;
    unsigned char status = 0;
    struct iovec iov = {&status,1};
    union { struct cmsghdr header; char data[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr msg = {.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.data,.msg_controllen=sizeof(control.data)};
    ssize_t n;
    do n = recvmsg(socket_fd,&msg,MSG_CMSG_CLOEXEC); while (n < 0 && errno == EINTR);
    if (n != 1) return JNI_FALSE;
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    if (!c) return status == 1 && !(msg.msg_flags & MSG_CTRUNC);
    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS || c->cmsg_len != CMSG_LEN(sizeof(int))) return JNI_FALSE;
    struct pollfd fence = {.fd=*(int *)CMSG_DATA(c),.events=POLLIN};
    int r;
    do r = poll(&fence,1,-1); while (r < 0 && errno == EINTR);
    close(fence.fd);
    return status == 2 && r == 1 && (fence.revents & POLLIN) && !(msg.msg_flags & MSG_CTRUNC);
}
