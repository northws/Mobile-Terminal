/* Exercise the actual vtest cache with mock gralloc and EGL. Real eventfds
 * must gate reuse even after the guest has destroyed its VirGL resource. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define EGL_NO_IMAGE_KHR NULL
enum {
    GL_NO_ERROR, GL_TEXTURE_2D, GL_TEXTURE_BINDING_2D, GL_TEXTURE_MAX_LEVEL, VIRGL_FORMAT_R8G8B8A8_UNORM, VIRGL_FORMAT_B8G8R8X8_UNORM, VIRGL_FORMAT_B8G8R8A8_UNORM,
    EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE,
    VIRGL_BIND_DISPLAY_TARGET = 1, VIRGL_BIND_SCANOUT = 2, VREND_STORAGE_GL_IMMUTABLE = 4,
    AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1, AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE = 2,
    AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT = 4,
};
typedef int EGLDisplay, EGLint;
typedef struct { unsigned width, height, layers, format, usage; } AHardwareBuffer_Desc;
typedef struct { EGLDisplay display; bool live; } AHardwareBuffer;
typedef AHardwareBuffer *EGLClientBuffer, *EGLImageKHR;
typedef EGLClientBuffer (*PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)(AHardwareBuffer *);
struct pipe_resource {
    struct { int count; } reference;
    unsigned bind, format, last_level, nr_samples, array_size, width0, height0, depth0;
};
struct vrend_resource {
    struct pipe_resource base;
    unsigned target, storage_bits, y_0_top;
    unsigned gl_id, memobj;
    void *egl_image, *gbm_bo;
    bool is_imported;
    int uml_retired;
    AHardwareBuffer *uml_ahb;
    EGLDisplay uml_display;
    EGLImageKHR uml_image;
};
struct vrend_texture {
    struct vrend_resource base;
    struct { int max_lod; } state;
    int cur_swizzle[4], cur_base, cur_max;
};
typedef unsigned GLuint;
typedef int GLint;
static GLuint next_name=1, bound, deleted;
static void glGetIntegerv(unsigned type, GLint *value) { assert(type==GL_TEXTURE_BINDING_2D); *value=bound; }
static void glGenTextures(unsigned n,GLuint *name) { assert(n==1); *name=++next_name; }
static void glBindTexture(unsigned target,GLuint name) { assert(target==GL_TEXTURE_2D); bound=name; }
static void glDeleteTextures(unsigned n,GLuint *name) { assert(n==1 && bound!=*name); deleted=*name; }
static void glTexParameteri(unsigned t,unsigned p,GLint v) { assert(t==GL_TEXTURE_2D && p==GL_TEXTURE_MAX_LEVEL && !v); }
static unsigned live;
static int current = 1, error;
static int AHardwareBuffer_allocate(const AHardwareBuffer_Desc *desc, AHardwareBuffer **out) {
    assert(desc->format == 1 && desc->layers == 1 && desc->usage == 6);
    *out = calloc(1, sizeof(**out));
    assert(*out);
    live++;
    return 0;
}
static void AHardwareBuffer_release(AHardwareBuffer *b) {
    assert(!b->live && live);
    live--;
    free(b);
}
static EGLClientBuffer mock_get_buffer(AHardwareBuffer *b) { return b; }
#define eglGetProcAddress(name) mock_get_buffer
static int eglGetCurrentDisplay(void) { return current; }
static EGLImageKHR eglCreateImageKHR(int d, int ctx, int type, EGLClientBuffer b, const int *attrs) {
    assert(ctx == EGL_NO_CONTEXT && type == EGL_NATIVE_BUFFER_ANDROID && attrs && !b->live);
    b->display = d;
    b->live = true;
    return b;
}
static void eglDestroyImageKHR(int d, EGLImageKHR image) {
    assert(image->live && image->display == d);
    image->live = false;
}
static void glEGLImageTargetTexture2DOES(unsigned target, EGLImageKHR image) {
    assert(target == GL_TEXTURE_2D && image->live && image->display == current);
}
static int glGetError(void) { return error; }
#include "uml-ahb.c"

static struct vrend_resource frame_size(unsigned width, unsigned height) {
    struct vrend_resource r = {.target = GL_TEXTURE_2D, .storage_bits = VREND_STORAGE_GL_IMMUTABLE,
        .base = {.width0 = width, .height0 = height, .array_size = 1, .depth0 = 1,
                 .bind = VIRGL_BIND_SCANOUT, .format = VIRGL_FORMAT_B8G8R8A8_UNORM}};
    assert(uml_bind_scanout(&r) && r.uml_retired < 0 && !r.storage_bits);
    return r;
}
static struct vrend_resource frame(unsigned width) { return frame_size(width, 1950); }
static int submit(struct vrend_resource *r) {
    int fd = r->uml_retired = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    assert(fd >= 0);
    uml_release_scanout(r);
    return fd;
}
int main(void) {
    alarm(5);
    assert(!setenv("UML_DISPLAY_SOCKET", "test", 1));
    struct vrend_resource first = frame(2778);
    int retired = submit(&first);
    struct vrend_resource pending = frame(2778);
    assert(pending.uml_ahb != first.uml_ahb && !uml_hits);
    uml_release_scanout(&pending); /* no lease */
    assert(!eventfd_write(retired, 1));
    current = 2;
    struct vrend_resource other = frame(2778);
    uml_release_scanout(&other);
    current = 1;
    other = frame(2720);
    uml_release_scanout(&other);
    assert(!uml_hits);
    struct vrend_resource reused = frame(2778);
    assert(uml_hits == 1 && reused.uml_ahb == first.uml_ahb && reused.uml_image == first.uml_image);
    assert(fcntl(retired, F_GETFD) < 0 && errno == EBADF);
    submit(&reused);
    for (unsigned i = 0; i < 20; ++i) {
        struct vrend_resource r = frame(2778);
        submit(&r);
        assert(live == (i ? 3u : 2u)); /* 3 desktop images fit in 64 MiB */
    }
    for (unsigned i = 0; i < ARRAY_SIZE(uml_pool); ++i) uml_evict(uml_pool+i);
    assert(!live);
    /* A 3200x2052 host at 2.625 density is 3657x2346 at integer DPR 3.
     * Leave the X11 limit intact and hold three fences for Wayland. */
    assert(!uml_scanout_dimensions(3657, 2346, 0));
    assert(uml_scanout_dimensions(3657, 2346, 1));
    assert(!uml_scanout_dimensions(4097, 1, 1));
    assert(uml_scanout_dimensions(4096, 2560, 1));
    assert(!uml_scanout_dimensions(4096, 2561, 1));
    assert(uml_scanout_cache_pixels(3657 * 2346) == 3 * 3657 * 2346);
    assert(uml_scanout_cache_pixels(4096 * 2560) == 30 * 1024 * 1024);
    assert(!setenv("UML_WAYLAND", "1", 1));
    int large[3];
    for (unsigned i = 0; i < 3; ++i) {
        struct vrend_resource r = frame_size(3657, 2346);
        large[i] = submit(&r);
    }
    assert(live == 3);
    assert(!eventfd_write(large[0], 1));
    unsigned before = uml_hits;
    struct vrend_resource r = frame_size(3657, 2346);
    assert(live == 3 && uml_hits == before + 1);
    uml_release_scanout(&r);
    for (unsigned i = 0; i < ARRAY_SIZE(uml_pool); ++i) uml_evict(uml_pool+i);
    assert(!live && !unsetenv("UML_WAYLAND"));
    struct vrend_resource bad = {.base=first.base, .target=GL_TEXTURE_2D};
    error = 1;
    assert(!uml_bind_scanout(&bad) && !live && !bad.uml_ahb);
    struct vrend_texture video = {.base = {.base = {.width0=1280,.height0=720,.array_size=1,.depth0=1,
        .format=VIRGL_FORMAT_R8G8B8A8_UNORM,.reference.count=2}, .target=GL_TEXTURE_2D,.gl_id=1}};
    GLuint name=1;
    bound=1;
    assert(!vrend_uml_video_target(&video.base,&name) && !live && !deleted);
    video.base.base.reference.count=1;
    assert(!vrend_uml_video_target(&video.base,&name) && !live && deleted==2 && name==1 && bound==1);
    error=0;
    AHardwareBuffer *ahb=vrend_uml_video_target(&video.base,&name);
    assert(ahb && live==1 && name==3 && bound==name && deleted==1);
    video.base.base.reference.count=2;
    assert(vrend_uml_video_target(&video.base,&name)==ahb && live==1);
    uml_release_scanout(&video.base);
    assert(!live);
    puts("UML AHB pool retirement, display, size, eviction and failed import passed");
}
