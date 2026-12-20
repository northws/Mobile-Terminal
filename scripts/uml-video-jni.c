/* Android-local only. Keep the acquired Image alive until the renderer has
 * finished sampling. No gralloc descriptor is exposed to the guest kernel. */
#include <android/hardware_buffer_jni.h>
#include "uml-video-cache.h"
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <linux/sync_file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <sys/socket.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <android/native_window_jni.h>
#include <media/NdkImageReader.h>
#include <pthread.h>
#include <stdlib.h>

// A late listener callback never dereferences reader state. A generation
// avoids a lost wakeup between a nonblocking acquisition and the wait.
static pthread_mutex_t ready_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static uint64_t generation;
static void on_available(void *context, AImageReader *reader) {
    (void)context; (void)reader;
    pthread_mutex_lock(&ready_lock);
    ++generation;
    pthread_cond_broadcast(&ready);
    pthread_mutex_unlock(&ready_lock);
}

#define METHOD(name) Java_dev_warpterminal_mobile_UmlVideoTextures_##name
JNIEXPORT jlong JNICALL METHOD(createReader)(JNIEnv *env, jobject self, jint w, jint h, jint capacity) {
    (void)env; (void)self;
    AImageReader *reader = NULL;
    if (AImageReader_newWithUsage(w, h, AIMAGE_FORMAT_PRIVATE, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE,
                                  capacity, &reader) != AMEDIA_OK) return 0;
    AImageReader_ImageListener listener = { .onImageAvailable = on_available };
    if (AImageReader_setImageListener(reader, &listener) != AMEDIA_OK) {
        AImageReader_delete(reader);
        return 0;
    }
    return (jlong)(uintptr_t)reader;
}

JNIEXPORT jobject JNICALL METHOD(readerSurface)(JNIEnv *env, jobject self, jlong handle) {
    (void)self;
    ANativeWindow *window = NULL;
    if (AImageReader_getWindow((AImageReader *)(uintptr_t)handle, &window) != AMEDIA_OK) return NULL;
    return ANativeWindow_toSurface(env, window);
}

JNIEXPORT void JNICALL METHOD(deleteReader)(JNIEnv *env, jobject self, jlong handle) {
    (void)env; (void)self;
    AImageReader_delete((AImageReader *)(uintptr_t)handle);
}

struct frame {
    AImage *image;
    int acquire;
    uint32_t crop[4];
};

// AImageReader_acquireNextImageAsync leaves the producer fence intact.
// Neither queuing the ticket nor fetching the hardware handle reads pixels.
JNIEXPORT jlong JNICALL METHOD(acquireFrame)(JNIEnv *env, jobject self, jlong handle, jint w, jint h) {
    (void)env; (void)self;
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline)) return 0;
    deadline.tv_sec += 2;
    struct frame *frame = calloc(1, sizeof(*frame));
    if (!frame) return 0;
    frame->acquire = -1;
    for (;;) {
        pthread_mutex_lock(&ready_lock);
        uint64_t before = generation;
        pthread_mutex_unlock(&ready_lock);
        media_status_t r = AImageReader_acquireNextImageAsync((AImageReader *)(uintptr_t)handle,
                                                             &frame->image, &frame->acquire);
        if (r == AMEDIA_OK) break;
        if (r != AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE) { free(frame); return 0; }
        pthread_mutex_lock(&ready_lock);
        int rc = 0;
        while (before == generation && !rc)
            rc = pthread_cond_timedwait_monotonic_np(&ready, &ready_lock, &deadline);
        pthread_mutex_unlock(&ready_lock);
        if (rc) { free(frame); return 0; }
    }
    AImageCropRect crop;
    if (AImage_getCropRect(frame->image, &crop) != AMEDIA_OK || crop.left < 0 || crop.top < 0 ||
        crop.right - crop.left != w || crop.bottom - crop.top != h) {
        AImage_deleteAsync(frame->image, frame->acquire);
        free(frame);
        return 0;
    }
    frame->crop[0] = htonl(crop.left);
    frame->crop[1] = htonl(crop.top);
    frame->crop[2] = htonl(w);
    frame->crop[3] = htonl(h);
    return (jlong)(uintptr_t)frame;
}

JNIEXPORT void JNICALL METHOD(retireFrame)(JNIEnv *env, jobject self, jlong handle, jint release) {
    (void)env; (void)self;
    struct frame *frame = (struct frame *)(uintptr_t)handle;
    // Unpublished/dropped frames still carry the producer's dependency.
    if (release >= 0 && frame->acquire >= 0) close(frame->acquire);
    AImage_deleteAsync(frame->image, release >= 0 ? release : frame->acquire);
    free(frame);
}

static bool valid_fence(int fd) {
    struct sync_file_info info = {0};
    int rc;
    do rc = ioctl(fd, SYNC_IOC_FILE_INFO, &info); while (rc < 0 && errno == EINTR);
    return !rc && info.status >= 0;
}

// Upper bits indicate a forwarded acquire fence. The low word is the
// owned release FD, -1 for synchronous completion, -2 on failure.
struct video_sender {
    uint64_t ids[VIDEO_IDS], recent[VIDEO_IDS], sequence;
};

static int transfer(struct frame *frame, int socket_fd, struct video_sender *sender) {
    int acquire = frame->acquire;
    if (acquire >= 0 && !valid_fence(acquire)) return -2;
    AHardwareBuffer *buffer = NULL;
    if (AImage_getHardwareBuffer(frame->image, &buffer) != AMEDIA_OK || !buffer) return -2;
    struct video_packet packet = {.id=video_buffer_id(buffer), .present=1};
    memcpy(packet.crop, frame->crop, sizeof(packet.crop));
    for (unsigned index = 0; index < VIDEO_IDS; ++index) {
        if (packet.id && packet.id == sender->ids[index]) {
            packet.slot = index;
            packet.present = 0;
            break;
        }
        if (sender->recent[index] < sender->recent[packet.slot]) packet.slot = index;
    }
    struct iovec bytes = {&packet, sizeof(packet)};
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
    ssize_t sent;
    do sent = sendmsg(socket_fd, &out, MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
    if (sent <= 0) return -2;
    while ((size_t)sent < sizeof(packet)) {
        ssize_t count = send(socket_fd, (const char *)&packet + sent, sizeof(packet) - sent, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -2;
        sent += count;
    }
    if (packet.present && AHardwareBuffer_sendHandleToUnixSocket(buffer,socket_fd)) return -2;
    sender->ids[packet.slot] = packet.id;
    sender->recent[packet.slot] = ++sender->sequence;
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
    if (!valid || status != 2 || !valid_fence(received)) { close(received); return -2; }
    return received;
}

static jlong exchange_frame(jlong handle, jint socket_fd, struct video_sender *sender) {
    struct frame *frame = (struct frame *)(uintptr_t)handle;
    int result = transfer(frame, socket_fd, sender);
    return (jlong)(frame->acquire >= 0) << 32 | (uint32_t)result;
}

JNIEXPORT jlong JNICALL METHOD(exchange)(JNIEnv *env, jobject self, jlong handle, jint socket_fd, jobject cache) {
    (void)self;
    if (!cache || (*env)->GetDirectBufferCapacity(env, cache) != sizeof(struct video_sender)) return -2;
    struct video_sender *sender = (*env)->GetDirectBufferAddress(env, cache);
    if (!sender || (uintptr_t)sender % _Alignof(struct video_sender)) return -2;
    return exchange_frame(handle, socket_fd, sender);
}
