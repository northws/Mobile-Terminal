/* A vtest worker owns exactly one client and one local X connection.
 * Keep the transfer inside Android. Never open a caller-selected display. */
#include <sys/un.h>
#include "uml-scanout-limits.h"
#include <stdio.h>
#include <xcb/xcb.h>
#ifdef __ANDROID__
#include "uml-send-frame.c"
#endif

static uint32_t geometry_xid;
static xcb_connection_t *uml_display(void)
{
   static xcb_connection_t *conn;
   if (conn && !xcb_connection_has_error(conn))
      return conn;
   if (conn) {
      xcb_disconnect(conn);
      conn = NULL;
   }
   const char *path = getenv("UMNETX_X11_PATH");
   struct sockaddr_un addr = { .sun_family = AF_UNIX };
   if (!path || path[0] != '/' || strlen(path) >= sizeof(addr.sun_path))
      return NULL;
   strcpy(addr.sun_path, path);
   int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
   if (fd < 0)
      return NULL;
   if (connect(fd, (struct sockaddr *)&addr, sizeof(addr))) {
      close(fd);
      return NULL;
   }
   geometry_xid = 0;
   conn = xcb_connect_to_fd(fd, NULL);
   return xcb_connection_has_error(conn) ? NULL : conn;
}

static uint32_t uml_present(struct vtest_context *ctx, const uint32_t *request)
{
   const uint32_t xid = request[1], w = request[2], h = request[3];
   const bool wayland = getenv("UML_WAYLAND") != NULL;
   if (!xid || !uml_scanout_dimensions(w, h, wayland)) {
      static unsigned refused;
      if (wayland && (++refused == 1 || refused % 240 == 0))
         fprintf(stderr, "UML-DISPLAY wayland %ux%u exceeds scanout limit count=%u\n", w, h, refused);
      return 1;
   }
   struct vtest_resource *res = util_hash_table_get(ctx->resource_table,
                                                     intptr_to_pointer(request[0]));
   struct virgl_renderer_resource_info info = {0};
   if (!res || virgl_renderer_resource_get_info(res->res_id, &info) ||
       info.width != w || info.height != h || info.depth != 1 ||
       (info.virgl_format != VIRGL_FORMAT_B8G8R8X8_UNORM &&
        info.virgl_format != VIRGL_FORMAT_B8G8R8A8_UNORM &&
        info.virgl_format != VIRGL_FORMAT_B8G8R8X8_SRGB &&
        info.virgl_format != VIRGL_FORMAT_B8G8R8A8_SRGB))
      return 2;
#ifdef __ANDROID__
   if (wayland) {
      int fence = -1, *retired = NULL;
      AHardwareBuffer *buffer = virgl_uml_scanout(res->res_id, &fence, &retired);
      uint32_t header[] = {xid, w, h, 0x574c0000u | (info.virgl_format == VIRGL_FORMAT_B8G8R8A8_UNORM),
                           request[4], request[5], request[6]};
      bool sent = buffer && uml_send_buffer(buffer, header, sizeof(header), retired, fence);
      if (fence >= 0) close(fence);
      static uint32_t frames, fallback;
      uint32_t count = sent ? ++frames : ++fallback;
      if (count == 1 || count % 240 == 0)
         fprintf(stderr, "UML-DISPLAY wayland %ux%u AHB=%u fallback=%u fence=%d\n", w, h, frames, fallback, fence >= 0);
      return sent ? 0 : 10;
   }
#endif
   xcb_connection_t *c = uml_display();
   if (!c)
      return 3;
   static uint32_t width, height;
   static uint8_t depth;
   xcb_generic_event_t *pending;
   while ((pending = xcb_poll_for_event(c))) {
      geometry_xid = 0;
      free(pending);
   }
   if (geometry_xid != xid || width != w || height != h) {
      uint32_t events = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
      // Pixmaps have geometry but cannot be watched. Issue both requests
      // together and consume BadWindow locally, then bypass caching for them.
      xcb_void_cookie_t watch = xcb_change_window_attributes_checked(c, xid, XCB_CW_EVENT_MASK, &events);
      xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(c, xcb_get_geometry(c, xid), NULL);
      xcb_generic_error_t *error = xcb_request_check(c, watch);
      geometry_xid = geometry && !error ? xid : 0;
      free(error);
      if (!geometry) return 4;
      width = geometry->width;
      height = geometry->height;
      depth = geometry->depth;
      free(geometry);
   }
   if (width != w || height != h || (depth != 24 && depth != 32)) return 5;

#ifdef __ANDROID__
   AHardwareBuffer *buffer = virgl_uml_scanout(res->res_id, NULL, NULL);
   static uint32_t direct, readbacks;
   uint32_t header[] = {xid, w, h, depth};
   bool shown = buffer && uml_send_buffer(buffer, header, sizeof(header), NULL, -1);
   if (shown) ++direct; else ++readbacks;
   if ((shown ? direct : readbacks) == 1 || (direct + readbacks) % 240 == 0)
      fprintf(stderr, "UML-DISPLAY %s %ux%u AHB=%u XCB=%u\n",
              shown ? "direct" : buffer ? "import-fallback" : "texture-fallback", w, h, direct, readbacks);
   if (shown) return 0;
#endif
   /* Bounded scratch space, reused for identical frame sizes. Keep one
    * synchronous completion per frame for backpressure and X error handling. */
   static struct iovec pixels;
   size_t size = (size_t)w * h * 4;
   if (size != pixels.iov_len) {
      free(pixels.iov_base);
      pixels.iov_base = calloc(1, size);
      pixels.iov_len = pixels.iov_base ? size : 0;
      if (!pixels.iov_base)
         return 6;
   }
   struct virgl_box box = { .w = w, .h = h, .d = 1 };
   if (virgl_renderer_transfer_read_iov(res->res_id, ctx->ctx_id, 0, w * 4,
                                        0, &box, 0, &pixels, 1))
      return 7;
   uint32_t limit = xcb_get_maximum_request_length(c);
   if (limit <= w + 8)
      return 8;
   uint32_t lines = (limit - 8) / w;
   xcb_gcontext_t gc = xcb_generate_id(c);
   xcb_create_gc(c, gc, xid, 0, NULL);
   for (uint32_t y = 0; y < h; y += lines) {
      uint32_t rows = MIN2(lines, h - y);
      xcb_put_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, xid, gc, w, rows, 0, y,
                    0, depth, w * rows * 4, (uint8_t *)pixels.iov_base + y * w * 4);
   }
   xcb_generic_error_t *error = xcb_request_check(c, xcb_free_gc_checked(c, gc));
   bool failed = error || xcb_connection_has_error(c);
   free(error);
   xcb_generic_event_t *event;
   while ((event = xcb_poll_for_event(c))) {
      geometry_xid = 0;
      if (!event->response_type)
         failed = true;
      free(event);
   }
   return failed ? 9 : 0;
}

int vtest_uml_present(uint32_t length_dw)
{
   struct vtest_context *ctx = vtest_get_current_context();
   uint32_t request[7];
   size_t size = getenv("UML_WAYLAND") ? sizeof(request) : 4 * sizeof(*request);
   if (!ctx->uml_present || !ctx->context_initialized || length_dw != size / 4 ||
       ctx->input->read(ctx->input, request, size) != (int)size)
      return -EINVAL;
   uint32_t status = uml_present(ctx, request);
   return vtest_block_write(ctx->out_fd, &status, sizeof(status)) < 0 ? -EIO : 0;
}
