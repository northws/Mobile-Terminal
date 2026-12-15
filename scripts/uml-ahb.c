/* Imported directly as the VirGL color attachment. With this allocation the
 * GPU writes the same Android buffer that TAWC samples as an external image.
 * Keep normal VirGL RGBA storage conventions (no GBM/BGRA swizzle). */
#include <android/hardware_buffer.h>
#include <epoxy/egl.h>

static bool uml_bind_scanout(struct vrend_resource *gr)
{
   struct pipe_resource *p = &gr->base;
   if (!getenv("UML_DISPLAY_SOCKET") || gr->target != GL_TEXTURE_2D ||
       !(p->bind & (VIRGL_BIND_DISPLAY_TARGET | VIRGL_BIND_SCANOUT)) ||
       (p->format != VIRGL_FORMAT_B8G8R8X8_UNORM && p->format != VIRGL_FORMAT_B8G8R8A8_UNORM) ||
       p->last_level || p->nr_samples > 1 || p->array_size != 1 || p->depth0 != 1 || gr->y_0_top ||
       p->width0 > 4096 || p->height0 > 4096 || p->width0 * p->height0 > 8388608)
      return false;
   const AHardwareBuffer_Desc desc = {
      .width = p->width0, .height = p->height0, .layers = 1,
      .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
      .usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT,
   };
   AHardwareBuffer *ahb = NULL;
   if (AHardwareBuffer_allocate(&desc, &ahb)) return false;
   EGLDisplay display = eglGetCurrentDisplay();
   PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC get_buffer =
      (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");
   EGLClientBuffer buffer = get_buffer ? get_buffer(ahb) : NULL;
   const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
   EGLImageKHR image = buffer ? eglCreateImageKHR(display, EGL_NO_CONTEXT,
                           EGL_NATIVE_BUFFER_ANDROID, buffer, attrs) : EGL_NO_IMAGE_KHR;
   if (image != EGL_NO_IMAGE_KHR) {
      glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
      GLenum err = glGetError();
      eglDestroyImageKHR(display, image);
      if (err == GL_NO_ERROR) {
         gr->storage_bits &= ~VREND_STORAGE_GL_IMMUTABLE;
         gr->uml_ahb = ahb;
         return true;
      }
   }
   AHardwareBuffer_release(ahb);
   return false;
}
