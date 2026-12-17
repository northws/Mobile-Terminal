/* UMV1 mode 6. The producer keeps the acquired image until our release
 * fence signals. Render PRIVATE YUV into the video texture using Vulkan,
 * or use a separate shared GLES context for non-exportable destinations. */
#include <arpa/inet.h>
#include <epoxy/gl.h>
#include <epoxy/egl.h>
#include <poll.h>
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

static int video_socket(const unsigned char *token)
{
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
       connect(fd,(struct sockaddr *)&addr,sizeof(addr)) ||
       getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&cred,&len) || cred.uid != getuid() ||
       send(fd,token,16,MSG_NOSIGNAL)!=16) { close(fd); return -1; }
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
   bool sent = sendmsg(fd,&msg,MSG_NOSIGNAL)==1;
   close(fence);
   return sent;
}

static unsigned video_blit(int fd, AHardwareBuffer *buffer, GLuint target, uint32_t crop[4])
{
   /* Each renderer worker owns one GL share group. */
   static EGLContext video;
   static GLuint program, fbo, texture;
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
      glGenFramebuffers(1,&fbo);
      glGenTextures(1,&texture);
   }
   PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC get_buffer =
      (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");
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
   if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE || glGetError()) goto finish;
   AHardwareBuffer_Desc desc;
   AHardwareBuffer_describe(buffer,&desc);
   if (crop[2]>desc.width || crop[3]>desc.height || crop[0]>desc.width-crop[2] || crop[1]>desc.height-crop[3]) goto finish;
   glViewport(0,0,crop[2],crop[3]);
   glUseProgram(program);
   glUniform4f(glGetUniformLocation(program,"crop"),(float)crop[0]/desc.width,(float)crop[1]/desc.height,
               (float)crop[2]/desc.width,(float)crop[3]/desc.height);
   glDrawArrays(GL_TRIANGLES,0,3);
   result = glGetError() ? 13 : 0;
finish:
   if (fbo) glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
   if (image) eglDestroyImageKHR(d,image);
   GLsync done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
   glFlush();
   bool async = !result && done && epoxy_has_egl_extension(d,"EGL_ANDROID_native_fence_sync") && video_send_fence(fd,video_acquire(d));
   if (!async) {
      glFinish();
      unsigned char status = result ? 0 : 1;
      if (send(fd,&status,1,MSG_NOSIGNAL)!=1) result = 14;
   }
   if (!eglMakeCurrent(d,draw,read,saved)) return 15;
   if (done) { glWaitSync(done,0,GL_TIMEOUT_IGNORED); glDeleteSync(done); }
   static unsigned frames;
   if (result || ++frames == 1 || frames%60 == 0)
      fprintf(stderr,"UML-DISPLAY video texture frames=%u fence=%d status=%u\n",frames,async,result);
   return result;
}

/* Queue the Vulkan release on the current vrend context. The decoder owns a
 * separate reference so it may recycle the input independently of the EGL wait. */
static bool video_wait_egl(EGLDisplay display, int fence)
{
   int copy = fcntl(fence,F_DUPFD_CLOEXEC,0);
   if (copy < 0) return false;
   EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID,copy,EGL_NONE};
   EGLSyncKHR sync = eglCreateSyncKHR(display,EGL_SYNC_NATIVE_FENCE_ANDROID,attrs);
   if (!sync) { close(copy); return false; }
   bool ok = eglWaitSyncKHR(display,sync,0) == EGL_TRUE;
   eglDestroySyncKHR(display,sync);
   return ok;
}

static unsigned video_convert(int fd, AHardwareBuffer *input, uint32_t handle,
                              GLuint texture, uint32_t crop[4])
{
   EGLDisplay d = eglGetCurrentDisplay();
   if (d && eglGetCurrentContext() && epoxy_has_egl_extension(d,"EGL_ANDROID_native_fence_sync") &&
       epoxy_has_egl_extension(d,"EGL_KHR_wait_sync")) {
      AHardwareBuffer *output = virgl_uml_video_target(handle,&texture);
      int ready = output ? video_acquire(d) : -1;
      if (ready >= 0) {
         /* On pre-submit failure GLES is still ordered on its own stream by
          * video_blit. On post-submit failure the Vulkan helper drains first. */
         int release = video_vk_blit(input,output,crop,ready);
         if (release >= 0) {
            bool gpu = video_wait_egl(d,release);
            bool async = gpu && video_send_fence(fd,fcntl(release,F_DUPFD_CLOEXEC,0));
            unsigned result = 0;
            if (!async) {
               struct pollfd p = {.fd=release,.events=POLLIN};
               int n;
               do n = poll(&p,1,-1); while (n<0 && errno==EINTR);
               unsigned char status = n==1 && (p.revents&POLLIN) ? 1 : 0;
               if (send(fd,&status,1,MSG_NOSIGNAL)!=1 || !status) result = 16;
            }
            close(release);
            static unsigned frames;
            ++frames;
            if (frames == 1 || frames%60 == 0 || result || !async)
               fprintf(stderr,"UML-DISPLAY video vulkan frames=%u gpu_wait=%d fence=%d status=%u\n",
                       frames,gpu,async,result);
            return result;
         }
      }
   }
   return video_blit(fd,input,texture,crop);
}

static unsigned video_import(struct vtest_context *ctx, const uint32_t *q)
{
   struct vtest_resource *res = util_hash_table_get(ctx->resource_table,intptr_to_pointer(q[0]));
   struct virgl_renderer_resource_info info = {0};
   if (!res || virgl_renderer_resource_get_info(res->res_id,&info) || !info.tex_id ||
       info.virgl_format != VIRGL_FORMAT_R8G8B8A8_UNORM || info.width != q[1] || info.height != q[2] ||
       info.depth != 1 || !q[1] || !q[2] || q[1]>1920 || q[2]>1080) return 2;
   int fd = video_socket((const unsigned char *)(q+3));
   if (fd < 0) return 3;
   unsigned result = 4;
   uint32_t crop[4];
   if (recv(fd,crop,sizeof(crop),MSG_WAITALL)==sizeof(crop)) {
      for (int i=0; i<4; ++i) crop[i]=ntohl(crop[i]);
      AHardwareBuffer *buffer = NULL;
      if (crop[2]==q[1] && crop[3]==q[2] && !AHardwareBuffer_recvHandleFromUnixSocket(fd,&buffer)) {
         result = video_convert(fd,buffer,res->res_id,info.tex_id,crop);
         AHardwareBuffer_release(buffer);
      }
   }
   close(fd);
   return result;
}

int vtest_uml_video(uint32_t words)
{
   struct vtest_context *ctx = vtest_get_current_context();
   uint32_t q[7];
   if (!ctx->uml_present || !ctx->context_initialized || words != 7 ||
       ctx->input->read(ctx->input,q,sizeof(q)) != (int)sizeof(q)) return -EINVAL;
   uint32_t result = video_import(ctx,q);
   return vtest_block_write(ctx->out_fd,&result,sizeof(result)) < 0 ? -EIO : 0;
}
