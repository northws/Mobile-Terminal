/* Included by virglrenderer.c on Android. The Android worker enables this
 * only after fork and only for a private vtest renderer. No sync-thread EGL
 * hooks enter this owner-thread TLS. */
#include <errno.h>
#include <fcntl.h>
/* virglrenderer.c already includes Mesa util/libsync.h. */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <epoxy/egl.h>

#define VIDEO_SYNC_CONTEXTS 24u
#define VIDEO_SYNC_TIMEOUT_MS 2000
static _Thread_local struct {
   EGLDisplay display;
   EGLSyncKHR latest;
   int fd;
   uint64_t epoch;
   EGLContext publisher;
   unsigned cross_context_waits;
   unsigned int next;
   struct { EGLContext context; uint64_t epoch; } seen[VIDEO_SYNC_CONTEXTS];
} video_sync = { .fd = -1 };

/* 1 signaled successfully, 0 pending, -1 broken. POLLIN alone can denote
 * an error-signaled fence. No unchecked status counts as a completion. */
static int video_sync_state(int fd, int timeout)
{
   struct pollfd pollfd = {.fd = fd, .events = POLLIN};
   struct timespec now;
   int64_t deadline = 0;
   if (timeout) {
      if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
      deadline = now.tv_sec * INT64_C(1000) + now.tv_nsec / 1000000 + timeout;
   }
   for (;;) {
      int n = poll(&pollfd, 1, timeout);
      if (n >= 0) {
         if (!n) return 0;
         if (!(pollfd.revents & (POLLIN | POLLERR))) return -1;
         struct sync_file_info info = {0};
         int r;
         do r = ioctl(fd, SYNC_IOC_FILE_INFO, &info); while (r < 0 && errno == EINTR);
         return r || info.status < 0 ? -1 : !!info.status;
      }
      if (errno != EINTR) return -1;
      if (!deadline) continue;
      if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
      int64_t left = deadline - now.tv_sec * INT64_C(1000) - now.tv_nsec / 1000000;
      if (left <= 0) return 0;
      timeout = left;
   }
}

static void video_sync_clear(void)
{
   if (video_sync.latest)
      eglDestroySyncKHR(video_sync.display, video_sync.latest);
   if (video_sync.fd >= 0) close(video_sync.fd);
   video_sync.latest = EGL_NO_SYNC_KHR;
   video_sync.fd = -1;
   video_sync.display = EGL_NO_DISPLAY;
}

static void video_sync_abort(const char *stage)
{
   /* Some vrend subcontext call sites ignore make_current's return value.
    * Continuing could expose an unfinished resource after successful ACK.
    * Public callers may use this only from a one-client forked worker. */
   fprintf(stderr, "UML-VideoSync fatal stage=%s\n", stage);
   _exit(75);
}

static void video_sync_forget(virgl_renderer_gl_context context)
{
   for (unsigned i = 0; i < VIDEO_SYNC_CONTEXTS; ++i)
      if (video_sync.seen[i].context == (EGLContext)context)
         video_sync.seen[i].context = EGL_NO_CONTEXT;
}

/* Idempotent per actual EGLContext creation and fence generation. Call
 * immediately after publication and on every renderer-thread EGL bind. */
static bool video_sync_wait_current(void)
{
   if (video_sync.fd < 0) return false;
   EGLContext current = eglGetCurrentContext();
   if (!current || eglGetCurrentDisplay() != video_sync.display)
      video_sync_abort("consumer-context");
   unsigned index = VIDEO_SYNC_CONTEXTS;
   for (unsigned i = 0; i < VIDEO_SYNC_CONTEXTS; ++i) {
      if (video_sync.seen[i].context == current) {
         if (video_sync.seen[i].epoch == video_sync.epoch) return false;
         index = i;
         break;
      }
   }
   int status = video_sync_state(video_sync.fd, 0);
   if (status > 0) { video_sync_clear(); return false; }
   if (status < 0) video_sync_abort("consumer-fence-status");
   if (eglWaitSyncKHR(video_sync.display, video_sync.latest, 0) != EGL_TRUE) {
      if (video_sync_state(video_sync.fd, VIDEO_SYNC_TIMEOUT_MS) != 1)
         video_sync_abort("consumer-server-wait");
      video_sync_clear();
      return false;
   }
   if (index == VIDEO_SYNC_CONTEXTS) index = video_sync.next++ % VIDEO_SYNC_CONTEXTS;
   video_sync.seen[index].context = current;
   video_sync.seen[index].epoch = video_sync.epoch;
   if (current != video_sync.publisher) {
      const unsigned n = ++video_sync.cross_context_waits;
      if (n == 1 || n % 120 == 0)
         fprintf(stderr,"UML-DISPLAY video cross-context waits=%u\n", n);
   }
   return true;
}

/* Call before any producer work, including the EGL fence used to acquire
 * into its Vulkan queue or into the dedicated EGL video context. */
void virgl_uml_video_predecessor(void)
{
   if (video_sync.fd >= 0) {
      int status = video_sync_state(video_sync.fd, 0);
      if (status < 0) video_sync_abort("predecessor-fence-status");
      if (status > 0) video_sync_clear();
   }
   video_sync_wait_current();
}

bool virgl_uml_video_wait_fd(int fd)
{
   return fd >= 0 && video_sync_state(fd, VIDEO_SYNC_TIMEOUT_MS) == 1;
}

/* The caller retains fd ownership. Only a release known to include the
 * previous GPU wait may replace the old timeline fence. */
bool virgl_uml_video_publish_fd(int fd)
{
   int status = video_sync_state(fd, 0);
   if (status < 0) video_sync_abort("writer-fence-status");
   if (status > 0) { video_sync_clear(); return false; }
   EGLDisplay d = eglGetCurrentDisplay();
   if (!d || !eglGetCurrentContext()) video_sync_abort("writer-context");
   int retained = fcntl(fd, F_DUPFD_CLOEXEC, 0);
   int imported = retained < 0 ? -1 : fcntl(fd, F_DUPFD_CLOEXEC, 0);
   EGLSyncKHR fence = EGL_NO_SYNC_KHR;
   if (imported >= 0) {
      /* Passing the descriptor transfers it to EGL. The original and
       * retained copies remain ours and available on any error. */
      EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, imported, EGL_NONE};
      fence = eglCreateSyncKHR(d, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
   }
   if (!fence) {
      if (retained >= 0) close(retained);
      if (!virgl_uml_video_wait_fd(fd)) video_sync_abort("writer-import");
      video_sync_clear();
      return false;
   }
   video_sync_clear();
   if (++video_sync.epoch == 0) video_sync_abort("epoch-overflow");
   video_sync.display = d;
   video_sync.latest = fence;
   video_sync.fd = retained;
   video_sync.publisher = eglGetCurrentContext();
   return video_sync_wait_current();
}

void virgl_uml_video_sync_reset(void)
{
   video_sync_clear();
   for (unsigned i = 0; i < VIDEO_SYNC_CONTEXTS; ++i)
      video_sync.seen[i].context = EGL_NO_CONTEXT;
}
