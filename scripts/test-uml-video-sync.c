/* Eventfds simulate readiness. EGL and the sync_file status query are mocked. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <linux/sync_file.h>
#include <sys/eventfd.h>
#include <poll.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdio.h>
#include <epoxy/egl.h>

#define CTX_A ((EGLContext)(uintptr_t)1)
#define CTX_B ((EGLContext)(uintptr_t)2)
#define CTX_C ((EGLContext)(uintptr_t)3)
#define DISPLAY ((EGLDisplay)(uintptr_t)4)
static EGLContext current;
static unsigned queued[4], created, destroyed;
static bool import_fail, wait_fail, driver_fail, timeout_success;
static unsigned timed_cpu_waits;
static _Thread_local bool in_sync_thread;
static int fake_poll(struct pollfd *p, nfds_t n, int timeout) {
   if (timeout > 0) {
      ++timed_cpu_waits;
      if (timeout_success) { p->revents = POLLIN; return 1; }
   }
   return poll(p,n,0);
}
static int fake_ioctl(int fd, unsigned long request, ...) {
   (void)fd;
   va_list ap;
   va_start(ap,request);
   struct sync_file_info *info = va_arg(ap,struct sync_file_info *);
   va_end(ap);
   assert(request == SYNC_IOC_FILE_INFO);
   info->status = driver_fail ? -EIO : 1;
   return 0;
}

EGLContext eglGetCurrentContext(void) { assert(!in_sync_thread); return current; }
EGLDisplay eglGetCurrentDisplay(void) { assert(!in_sync_thread); return DISPLAY; }
EGLSyncKHR eglCreateSyncKHR(EGLDisplay d, EGLenum kind, const EGLint *a) {
   assert(d == DISPLAY && kind == EGL_SYNC_NATIVE_FENCE_ANDROID && a[2] == EGL_NONE);
   assert(a[0] == EGL_SYNC_NATIVE_FENCE_FD_ANDROID && a[1] >= 0);
   assert(close(a[1]) == 0);
   if (import_fail) return EGL_NO_SYNC_KHR;
   return (EGLSyncKHR)(uintptr_t)++created;
}
EGLBoolean eglDestroySyncKHR(EGLDisplay d, EGLSyncKHR s) {
   assert(d == DISPLAY && s);
   ++destroyed;
   return EGL_TRUE;
}
EGLint eglWaitSyncKHR(EGLDisplay d, EGLSyncKHR s, EGLint flags) {
   assert(d == DISPLAY && s == (EGLSyncKHR)(uintptr_t)created && !flags);
   if (wait_fail) return EGL_FALSE;
   assert(current && (uintptr_t)current <= 3);
   ++queued[(uintptr_t)current];
   return EGL_TRUE;
}

#define poll fake_poll
#define ioctl fake_ioctl
typedef void *virgl_renderer_gl_context;
#include "uml-video-sync.h"
#undef poll
#undef ioctl

static void make_current(EGLContext ctx) { current = ctx; video_sync_wait_current(); }
static unsigned n(EGLContext ctx) { return queued[(uintptr_t)ctx]; }
static void *sync_thread(void *unused) {
   (void)unused;
   in_sync_thread = true;
   assert(video_sync.fd == -1);
   video_sync_wait_current();
   return NULL;
}
static void fail_run(bool error_status) {
   pid_t p = fork();
   assert(p >= 0);
   if (p == 0) {
      int fd = eventfd(error_status, EFD_CLOEXEC|EFD_NONBLOCK);
      assert(fd >= 0);
      driver_fail = error_status;
      wait_fail = !error_status;
      make_current(CTX_A);
      virgl_uml_video_publish_fd(fd);
      _exit(1);
   }
   int status;
   assert(waitpid(p,&status,0) == p && WIFEXITED(status) && WEXITSTATUS(status) == 75);
}
int main(void) {
   int f1 = eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK), f2 = eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
   assert(f1 >= 0 && f2 >= 0);
   make_current(CTX_A);
   virgl_uml_video_publish_fd(f1);
   assert(n(CTX_A) == 1 && !timed_cpu_waits);
   pthread_t other;
   assert(!pthread_create(&other,NULL,sync_thread,NULL));
   assert(!pthread_join(other,NULL));
   // A/B/C represent three binds during just one vtest SUBMIT.
   make_current(CTX_B);
   make_current(CTX_C);
   make_current(CTX_A);
   assert(n(CTX_A) == 1 && n(CTX_B) == 1 && n(CTX_C) == 1);
   printf("PASS publication plus three context binds during one SUBMIT\n");
   // Reusing an EGLContext numeric handle must not inherit the old watermark.
   video_sync_forget(CTX_C);
   make_current(CTX_C);
   assert(n(CTX_C) == 2);
   printf("PASS EGLContext destruction and handle reuse\n");
   // Contract: the producer must place a native fence after this wait.
   virgl_uml_video_predecessor();
   assert(n(CTX_C) == 2);
   virgl_uml_video_publish_fd(f2);
   assert(n(CTX_C) == 3 && created == 2 && destroyed == 1);
   make_current(CTX_B);
   assert(n(CTX_B) == 2 && !timed_cpu_waits);
   assert(write(f2,&(uint64_t){1},sizeof(uint64_t)) == (ssize_t)sizeof(uint64_t));
   make_current(CTX_A);
   assert(n(CTX_A) == 1 && destroyed == 2 && video_sync.fd == -1);
   printf("PASS timeline replacement, completed-fence retirement and no blocking hot-path poll\n");
   import_fail = true;
   timeout_success = true;
   virgl_uml_video_publish_fd(f1);
   assert(!video_sync.latest && video_sync.fd == -1 && timed_cpu_waits == 1);
   import_fail = false;
   wait_fail = true;
   virgl_uml_video_publish_fd(f1);
   assert(!video_sync.latest && video_sync.fd == -1 && timed_cpu_waits == 2);
   wait_fail = timeout_success = false;
   assert(close(f1) == 0 && close(f2) == 0);
   printf("PASS retained original FD and bounded checked fallback for import/wait failure\n");
   fflush(stdout);
   fail_run(true);
   fail_run(false);
   printf("PASS failed fences or unavailable waits fail closed in private workers\n");
   virgl_uml_video_sync_reset();
   assert(created == destroyed);
   return 0;
}
