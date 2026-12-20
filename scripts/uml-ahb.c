/* Imported directly as the VirGL color attachment. With this allocation the
 * GPU writes the same Android buffer that TAWC samples as an external image.
 * Keep normal VirGL RGBA storage conventions (no GBM/BGRA swizzle). */
#include <android/hardware_buffer.h>
#include <epoxy/egl.h>

#include <sys/eventfd.h>
#include "uml-scanout-limits.h"

/* Per forked vtest worker. Only recycle after both resource destruction and
 * retirement by the compositor. Losing a notification just loses a cache hit. */
struct uml_cached_image {
   AHardwareBuffer *buffer;
   EGLDisplay display;
   EGLImageKHR image;
   int retired;
   unsigned w, h;
};
static struct uml_cached_image uml_pool[6];
static unsigned uml_cursor, uml_allocs, uml_hits;

static void uml_evict(struct uml_cached_image *slot)
{
   if (!slot->buffer) return;
   close(slot->retired);
   eglDestroyImageKHR(slot->display, slot->image);
   AHardwareBuffer_release(slot->buffer);
   slot->buffer = NULL;
}

static void uml_release_scanout(struct vrend_resource *gr)
{
   unsigned w = gr->base.width0, h = gr->base.height0;
   struct uml_cached_image entry = {gr->uml_ahb, gr->uml_display, gr->uml_image, gr->uml_retired, w, h};
   if (entry.retired < 0) {
      eglDestroyImageKHR(entry.display, entry.image);
      AHardwareBuffer_release(entry.buffer);
      return;
   }
   unsigned capacity = ARRAY_SIZE(uml_pool);
   unsigned pixels = w * h;
   const unsigned budget = uml_scanout_cache_pixels(pixels);
   for (unsigned i = 0; i < capacity; ++i)
      if (uml_pool[i].buffer) pixels += uml_pool[i].w * uml_pool[i].h;
   /* Leave room for three matching frames while their release fences
    * retire. The smaller window budget is unchanged. */
   do {
      struct uml_cached_image *slot = &uml_pool[uml_cursor++ % capacity];
      if (slot->buffer) pixels -= slot->w * slot->h;
      uml_evict(slot);
      if (pixels <= budget) {
         *slot = entry;
         return;
      }
   } while (true);
}

static bool uml_bind_image(struct vrend_resource *gr, bool video)
{
   struct pipe_resource *p = &gr->base;
   if (!getenv("UML_DISPLAY_SOCKET") || gr->target != GL_TEXTURE_2D ||
       (video ? p->format != VIRGL_FORMAT_R8G8B8A8_UNORM :
          (!(p->bind & (VIRGL_BIND_DISPLAY_TARGET | VIRGL_BIND_SCANOUT)) ||
           (p->format != VIRGL_FORMAT_B8G8R8X8_UNORM && p->format != VIRGL_FORMAT_B8G8R8A8_UNORM))) ||
       p->last_level || p->nr_samples > 1 || p->array_size != 1 || gr->y_0_top ||
       p->depth0 != 1 ||
       !uml_scanout_dimensions(p->width0, p->height0, !video && getenv("UML_WAYLAND")))
      return false;
   const AHardwareBuffer_Desc desc = {
      .width = p->width0, .height = p->height0, .layers = 1,
      .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
      .usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT,
   };
   AHardwareBuffer *ahb = NULL;
   EGLDisplay display = eglGetCurrentDisplay();
   EGLImageKHR image = EGL_NO_IMAGE_KHR;
   for (unsigned i = 0; !video && i < ARRAY_SIZE(uml_pool); ++i) {
      struct uml_cached_image *slot = &uml_pool[i];
      eventfd_t done;
      if (!slot->buffer || slot->display != display || slot->w != desc.width || slot->h != desc.height ||
          eventfd_read(slot->retired, &done) != 0) continue;
      close(slot->retired);
      ahb = slot->buffer;
      image = slot->image;
      slot->buffer = NULL;
      ++uml_hits;
      break;
   }
   const bool from_pool = ahb != NULL;
   if (!ahb) {
      if (AHardwareBuffer_allocate(&desc, &ahb)) return false;
      ++uml_allocs;
      PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC get_buffer =
         (PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");
      EGLClientBuffer buffer = get_buffer ? get_buffer(ahb) : NULL;
      const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
      if (buffer) image = eglCreateImageKHR(display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, buffer, attrs);
   }
   if ((uml_hits + uml_allocs) % 120 == 0 || uml_hits + uml_allocs == 4)
      fprintf(stderr, "UML-DISPLAY pool alloc=%u reuse=%u\n", uml_allocs, uml_hits);
   if (image != EGL_NO_IMAGE_KHR) {
      glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
      if (from_pool || glGetError() == GL_NO_ERROR) {
         gr->storage_bits &= ~VREND_STORAGE_GL_IMMUTABLE;
         gr->uml_ahb = ahb;
         gr->uml_display = display;
         gr->uml_image = image;
         gr->uml_retired = -1;
         return true;
      }
      eglDestroyImageKHR(display, image);
   }
   AHardwareBuffer_release(ahb);
   return false;
}

static bool uml_bind_scanout(struct vrend_resource *gr)
{
   return uml_bind_image(gr, false);
}

/* Upgrade only the named video destination, before the first view refers to
 * its GL name. Existing views retain the original texture and use GLES. */
void *vrend_uml_video_target(struct vrend_resource *gr, uint32_t *texture)
{
   if (!texture || *texture != gr->gl_id || !gr->gl_id || gr->target != GL_TEXTURE_2D ||
       gr->base.format != VIRGL_FORMAT_R8G8B8A8_UNORM || gr->egl_image || gr->gbm_bo ||
       gr->is_imported || gr->memobj || gr->base.width0 > 1920 || gr->base.height0 > 1080)
      return NULL;
   if (gr->uml_ahb) return gr->uml_ahb;
   if (gr->base.reference.count != 1) return NULL;
   GLint saved = 0;
   GLuint name = 0;
   glGetIntegerv(GL_TEXTURE_BINDING_2D, &saved);
   glGenTextures(1, &name);
   if (!name) return NULL;
   glBindTexture(GL_TEXTURE_2D, name);
   if (!uml_bind_image(gr, true)) {
      glBindTexture(GL_TEXTURE_2D, saved);
      glDeleteTextures(1, &name);
      return NULL;
   }
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
   glBindTexture(GL_TEXTURE_2D, (GLuint)saved == gr->gl_id ? name : (GLuint)saved);
   glDeleteTextures(1, &gr->gl_id);
   gr->gl_id = *texture = name;
   struct vrend_texture *gt = (struct vrend_texture *)gr;
   gt->state.max_lod = -1;
   gt->cur_swizzle[0] = gt->cur_swizzle[1] = gt->cur_swizzle[2] = gt->cur_swizzle[3] = -1;
   gt->cur_base = -1;
   gt->cur_max = 0;
   return gr->uml_ahb;
}
