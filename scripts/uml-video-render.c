/* UMV1 mode 6. The producer keeps the acquired image until our release
 * fence signals. Render PRIVATE YUV into the video texture using Vulkan,
 * or use a separate shared GLES context for non-exportable destinations. */
#include <arpa/inet.h>
#include <epoxy/gl.h>
#include <epoxy/egl.h>
#include <poll.h>
#ifndef SYNC_IOC_MERGE
#include <linux/sync_file.h>
#endif
#include <sys/ioctl.h>
#include "uml-video-cache.h"
static void video_close_peer(void);
#define VIDEO_IDLE_CLOSE video_close_peer
#include "uml-video-vulkan.h"

static GLuint video_shader(GLenum kind, const char *text)
{
   GLuint shader = glCreateShader(kind);
   glShaderSource(shader, 1, &text, NULL);
   glCompileShader(shader);
   GLint ok = 0;
   glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
   if (ok) return shader;
   glDeleteShader(shader);
   return 0;
}

static GLuint video_program(void)
{
   GLuint vs = video_shader(GL_VERTEX_SHADER,
      "#version 300 es\n"
      "out vec2 uv;uniform vec4 crop;void main(){"
      "vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(2.*p-1.,0.,1.);uv=crop.xy+p*crop.zw;}");
   GLuint fs = video_shader(GL_FRAGMENT_SHADER,
      "#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\n"
      "precision highp float;uniform highp samplerExternalOES frame;"
      "in vec2 uv;out vec4 rgba;void main(){rgba=vec4(texture(frame,uv).rgb,1.);}");
   GLuint p = glCreateProgram();
   if (vs) glAttachShader(p, vs);
   if (fs) glAttachShader(p, fs);
   glLinkProgram(p);
   glDeleteShader(vs);
   glDeleteShader(fs);
   GLint ok = 0;
   glGetProgramiv(p, GL_LINK_STATUS, &ok);
   if (ok) return p;
   glDeleteProgram(p);
   return 0;
}

static int video_peer = -1;
static struct video_registry video_buffers;
static void video_close_peer(void)
{
   if (video_peer < 0) return;
   close(video_peer);
   video_peer = -1;
   video_forget(&video_buffers);
}
static size_t video_send_bytes(int fd, const void *data, size_t size)
{
   size_t offset = 0;
   while (offset < size) {
      ssize_t count = send(fd, (const unsigned char *)data + offset, size - offset, MSG_NOSIGNAL);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) break;
      offset += count;
   }
   return offset;
}

static int video_connect(int fd, struct sockaddr_un *addr)
{
   int result;
   do result = connect(fd, (struct sockaddr *)addr, sizeof(*addr));
   while (result < 0 && errno == EINTR);
   return result < 0 && errno == EISCONN ? 0 : result;
}

static int video_socket(const unsigned char *token)
{
   pthread_mutex_lock(&video_vk_mutex);
   int old = video_peer;
   video_peer = -1;
   pthread_mutex_unlock(&video_vk_mutex);
   if (old >= 0) {
      size_t sent = video_send_bytes(old, token, 16);
      if (sent == 16) return old;
      close(old);
      video_forget(&video_buffers);
      /* Reconnect only if the previous broker received no token bytes. */
      if (sent > 0) return -1;
   }
   const char *path = getenv("UML_VIDEO_SOCKET");
   struct sockaddr_un addr = {.sun_family=AF_UNIX};
   if (!path || path[0]!='/' || strlen(path) >= sizeof(addr.sun_path)) return -1;
   strcpy(addr.sun_path,path);
   int fd = socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
   if (fd < 0) return -1;
   struct timeval timeout = {.tv_sec=3};
   struct ucred cred;
   socklen_t len = sizeof(cred);
   if (setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)) ||
       setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout)) ||
       video_connect(fd, &addr) ||
       getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&cred,&len) || cred.uid != getuid() ||
       video_send_bytes(fd,token,16)!=16) { close(fd); return -1; }
   return fd;
}

static int video_acquire(EGLDisplay display)
{
   EGLSyncKHR sync = eglCreateSyncKHR(display,EGL_SYNC_NATIVE_FENCE_ANDROID,NULL);
   if (sync == EGL_NO_SYNC_KHR) return -1;
   glFlush();
   int fence = eglDupNativeFenceFDANDROID(display,sync);
   eglDestroySyncKHR(display,sync);
   return fence;
}

static bool video_send_fence(int fd, int fence)
{
   if (fence < 0) return false;
   unsigned char status = 2;
   struct iovec iov = {&status,1};
   union { struct cmsghdr header; char data[CMSG_SPACE(sizeof(int))]; } control = {0};
   struct msghdr msg = {.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.data,.msg_controllen=sizeof(control.data)};
   struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
   c->cmsg_level = SOL_SOCKET;
   c->cmsg_type = SCM_RIGHTS;
   c->cmsg_len = CMSG_LEN(sizeof(int));
   memcpy(CMSG_DATA(c),&fence,sizeof(fence));
   ssize_t sent;
   do sent = sendmsg(fd, &msg, MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
   return sent == 1;
}

/* The producer gets an independent reference before any EGL import failure
 * can abort the isolated worker. EGL descriptors never leave Android. */
static unsigned video_complete(int fd, int release, bool *gpu_wait)
{
   *gpu_wait = false;
   if (release < 0) {
      unsigned char ok = 1;
      return video_send_bytes(fd,&ok,1)==1 ? 0 : 14;
   }
   if (!video_send_fence(fd,release)) {
      bool done = virgl_uml_video_wait_fd(release);
      close(release);
      // No ACK may expose a texture whose previous writer is still running.
      // This is the private, one-client renderer fork.
      if (!done) _exit(75);
      return 14;
   }
   *gpu_wait = virgl_uml_video_publish_fd(release);
   close(release);
   return 0;
}

static unsigned video_blit(int fd, AHardwareBuffer *buffer, GLuint target, uint32_t crop[4])
{
   /* Each renderer worker owns one GL share group. */
   static EGLContext video;
   static GLuint program, fbo, texture;
   static GLint crop_uniform;
   static PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC get_buffer;
   EGLDisplay d = eglGetCurrentDisplay();
   EGLContext saved = eglGetCurrentContext();
   EGLSurface read = eglGetCurrentSurface(EGL_READ), draw = eglGetCurrentSurface(EGL_DRAW);
   if (!saved || !d) return 5;
   if (!video) {
      EGLint id = 0, count = 0;
      EGLConfig config = NULL;
      if (eglQueryContext(d,saved,EGL_CONFIG_ID,&id) && id) {
         EGLint attrs[] = {EGL_CONFIG_ID,id,EGL_NONE};
         if (!eglChooseConfig(d,attrs,&config,1,&count) || !count) return 6;
      }
      EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
      video = eglCreateContext(d,config,saved,attrs);
      if (!video) return 7;
   }
   GLsync ready = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
   if (!ready) return 8;
   glFlush();
   if (!eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,video)) { glDeleteSync(ready); return 9; }
   glWaitSync(ready,0,GL_TIMEOUT_IGNORED);
   glDeleteSync(ready);
   unsigned result = 10;
   EGLImageKHR image = EGL_NO_IMAGE_KHR;
   if (!program) {
      program = video_program();
      if (!program) goto finish;
      crop_uniform = glGetUniformLocation(program,"crop");
      get_buffer = (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");
      glGenFramebuffers(1,&fbo);
      glGenTextures(1,&texture);
   }
   EGLClientBuffer native = get_buffer ? get_buffer(buffer) : NULL;
   EGLint params[] = {EGL_IMAGE_PRESERVED_KHR,EGL_TRUE,EGL_NONE};
   if (native) image = eglCreateImageKHR(d,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,native,params);
   result = 11;
   if (!image) goto finish;
   glBindTexture(GL_TEXTURE_EXTERNAL_OES,texture);
   glTexParameteri(GL_TEXTURE_EXTERNAL_OES,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
   glTexParameteri(GL_TEXTURE_EXTERNAL_OES,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
   glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES,image);
   glBindFramebuffer(GL_FRAMEBUFFER,fbo);
   glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
   result = 12;
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) goto finish;
   AHardwareBuffer_Desc desc;
   AHardwareBuffer_describe(buffer,&desc);
   if (crop[2]>desc.width || crop[3]>desc.height || crop[0]>desc.width-crop[2] || crop[1]>desc.height-crop[3]) goto finish;
   glViewport(0,0,crop[2],crop[3]);
   glUseProgram(program);
   glUniform4f(crop_uniform,(float)crop[0]/desc.width,(float)crop[1]/desc.height,
               (float)crop[2]/desc.width,(float)crop[3]/desc.height);
   glDrawArrays(GL_TRIANGLES,0,3);
   result = glGetError() ? 13 : 0;
finish:
   if (fbo) glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
   if (image) eglDestroyImageKHR(d,image);
   int release = !result && epoxy_has_egl_extension(d,"EGL_ANDROID_native_fence_sync") &&
                 epoxy_has_egl_extension(d,"EGL_KHR_wait_sync") ? video_acquire(d) : -1;
   bool async = release >= 0;
   if (!async) glFinish();
   if (!eglMakeCurrent(d,draw,read,saved)) {
      /* If GPU work remains, protect the decoder's input even on restore
       * failure before exiting the single-client fork. */
      if (release >= 0) {
         if (!video_send_fence(fd,release)) (void)virgl_uml_video_wait_fd(release);
         close(release);
      }
      _exit(75);
   }
   bool gpu_wait;
   if (!result) result = video_complete(fd,release,&gpu_wait);
   else {
      unsigned char failed = 0;
      if (video_send_bytes(fd,&failed,1)!=1) result = 14;
   }
   static unsigned frames;
   if (result || ++frames == 1 || frames%60 == 0)
      fprintf(stderr,"UML-DISPLAY video texture frames=%u fence=%d status=%u\n",frames,async,result);
   return result;
}

static unsigned video_convert(int fd, AHardwareBuffer *input, uint32_t handle,
                              GLuint texture, uint32_t crop[4], int acquire)
{
   EGLDisplay d = eglGetCurrentDisplay();
   if (d && eglGetCurrentContext() && epoxy_has_egl_extension(d,"EGL_ANDROID_native_fence_sync") &&
       epoxy_has_egl_extension(d,"EGL_KHR_wait_sync")) {
      AHardwareBuffer *output = virgl_uml_video_target(handle,&texture);
      int ready = output ? video_acquire(d) : -1;
      if (ready >= 0 && acquire >= 0) {
         struct sync_merge_data merge = {.name="uml-video", .fd2=acquire, .fence=-1};
         int rc;
         do rc = ioctl(ready, SYNC_IOC_MERGE, &merge); while (rc < 0 && errno == EINTR);
         close(ready);
         ready = rc ? -1 : merge.fence;
      }
      if (ready >= 0) {
         /* On pre-submit failure GLES is still ordered on its own stream by
          * video_blit. On post-submit failure the Vulkan helper drains first. */
         int release;
         if (video_vk_blit(input,output,crop,ready,&release)) {
            bool gpu_wait;
            unsigned result = video_complete(fd,release,&gpu_wait);
            static unsigned frames;
            if (++frames == 1 || frames%60 == 0 || result)
               fprintf(stderr,"UML-DISPLAY video vulkan frames=%u gpu_wait=%d fence=%d status=%u\n",
                       frames,gpu_wait,release >= 0,result);
            return result;
         }
      }
   }
   if (acquire >= 0 && !virgl_uml_video_wait_fd(acquire)) return 15;
   return video_blit(fd,input,texture,crop);
}

static unsigned video_import(struct vtest_context *ctx, const uint32_t *q)
{
   struct vtest_resource *res = util_hash_table_get(ctx->resource_table,intptr_to_pointer(q[0]));
   struct virgl_renderer_resource_info info = {0};
   if (!res || virgl_renderer_resource_get_info(res->res_id,&info) || !info.tex_id ||
       info.virgl_format != VIRGL_FORMAT_R8G8B8A8_UNORM || info.width != q[1] || info.height != q[2] ||
       info.depth != 1 || !q[1] || !q[2] || q[1]>1920 || q[2]>1080) return 2;
   /* Video publication is serialized on the worker. A new native fence
    * now covers every prior video write through the acquire chain. */
   virgl_uml_video_predecessor();
   int fd = video_socket((const unsigned char *)(q+3));
   if (fd < 0) return 3;
   unsigned result = 4;
   struct video_packet packet;
   uint32_t *crop = packet.crop;
   int acquire = -1;
   bool valid = true;
   size_t received = 0;
   while (valid && received < sizeof(packet)) {
      struct iovec part = {(unsigned char *)&packet + received, sizeof(packet) - received};
      union { struct cmsghdr header; char data[CMSG_SPACE(sizeof(int))]; } rights = {0};
      struct msghdr message = {.msg_iov=&part,.msg_iovlen=1,.msg_control=rights.data,.msg_controllen=sizeof(rights)};
      ssize_t count = recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) { valid = false; break; }
      received += count;
      if (message.msg_flags & (MSG_CTRUNC | MSG_TRUNC)) valid = false;
      for (struct cmsghdr *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
         if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) {
            valid = false;
            continue;
         }
         if (header->cmsg_len != CMSG_LEN(sizeof(int))) valid = false;
         for (size_t offset = 0; CMSG_LEN(offset + sizeof(int)) <= header->cmsg_len; offset += sizeof(int)) {
            int descriptor;
            memcpy(&descriptor, CMSG_DATA(header) + offset, sizeof(descriptor));
            if (acquire < 0) acquire = descriptor;
            else { valid = false; close(descriptor); }
         }
      }
   }
   if (valid) {
      for (int i=0; i<4; ++i) crop[i]=ntohl(crop[i]);
      if (crop[2]==q[1] && crop[3]==q[2]) {
         AHardwareBuffer *buffer = video_receive(fd, &packet, &video_buffers);
         if (buffer) result = video_convert(fd,buffer,res->res_id,info.tex_id,crop,acquire);
      }
   }
   if (acquire >= 0) close(acquire);
   if (result) {
      close(fd);
      video_forget(&video_buffers);
   } else {
      pthread_mutex_lock(&video_vk_mutex);
      video_peer = fd;
      video_note_submit();
      pthread_mutex_unlock(&video_vk_mutex);
   }
   return result;
}

int vtest_uml_video(uint32_t words)
{
   struct vtest_context *ctx = vtest_get_current_context();
   uint32_t async = 0x554d4131u;
   uint32_t q[8];
   if (!ctx->uml_present || !ctx->context_initialized || (words != 7 && words != 8)) return -EINVAL;
   const int bytes = words * sizeof(uint32_t);
   if (ctx->input->read(ctx->input,q,bytes) != bytes) return -EINVAL;
   if (words == 7 && !q[0] && q[1] == async && !q[2])
      return vtest_block_write(ctx->out_fd,&async,sizeof(async)) < 0 ? -EIO : 0;
   if (words == 8 && q[7] != async) return -EINVAL;
   uint32_t result = video_import(ctx,q);
   if (words == 8) {
      // This command is restricted to an isolated single-client worker.
      // The native wait is published before dispatching the next command.
      // Never run later texture reads if the import failed.
      static unsigned frames;
      if (result || (++frames == 1 && getenv("UML_VIDEO_STATS")))
         fprintf(stderr,"UML-DISPLAY video async status=%u\n",result);
      if (result) _exit(75);
      return 0;
   }
   return vtest_block_write(ctx->out_fd,&result,sizeof(result)) < 0 ? -EIO : 0;
}
