/* Exercise the actual presentation code against an isolated Xvfb. Only
 * vtest's resource table, stream and GPU readback are simulated here. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#include <xcb/xcb.h>

#define MIN2(x,y) ((x) < (y) ? (x) : (y))
#define intptr_to_pointer(x) ((void *)(uintptr_t)(x))
enum { VIRGL_FORMAT_B8G8R8X8_UNORM = 1, VIRGL_FORMAT_B8G8R8A8_UNORM,
       VIRGL_FORMAT_B8G8R8X8_SRGB, VIRGL_FORMAT_B8G8R8A8_SRGB };
struct virgl_renderer_resource_info { uint32_t width, height, depth, virgl_format; };
struct virgl_box { uint32_t w, h, d; };
struct vtest_input { int (*read)(struct vtest_input *, void *, int); };
struct vtest_resource { unsigned res_id; };
struct vtest_context {
    struct vtest_input *input;
    struct vtest_resource *resource_table;
    int out_fd, ctx_id;
    bool context_initialized, uml_present;
};
static struct vtest_context ctx;
static struct vtest_context *vtest_get_current_context(void) { return &ctx; }
static struct vtest_resource *util_hash_table_get(struct vtest_resource *r, void *key) {
    return key == intptr_to_pointer(17) ? r : NULL;
}
static uint32_t request[4] = {17, 0, 37, 5}, status, color, transfers;
static int read_request(struct vtest_input *in, void *dst, int size) {
    assert(in == ctx.input && size == sizeof(request));
    memcpy(dst, request, size);
    return size;
}
static int vtest_block_write(int fd, void *src, int size) {
    assert(fd == ctx.out_fd && size == sizeof(status));
    memcpy(&status, src, size);
    return size;
}
static struct virgl_renderer_resource_info info = {37, 5, 1, VIRGL_FORMAT_B8G8R8X8_UNORM};
static int virgl_renderer_resource_get_info(unsigned id, struct virgl_renderer_resource_info *out) {
    assert(id == 99);
    *out = info;
    return 0;
}
static int virgl_renderer_transfer_read_iov(unsigned id, int context, int level, unsigned stride,
        int layer_stride, struct virgl_box *box, int offset, struct iovec *iov, int count) {
    assert(id == 99 && context == 11 && !level && !layer_stride && !offset && count == 1);
    assert(box->d == 1 && box->w == 37 && box->h == 5 && stride == 37 * 4);
    assert(iov->iov_len == stride * box->h);
    for (unsigned i = 0; i < box->w * box->h; ++i)
        ((uint32_t *)iov->iov_base)[i] = color + i;
    ++transfers;
    return 0;
}
// Force two rows per request and a final single row.
#define xcb_get_maximum_request_length(c) (2 * 37u + 8)
#include "uml-x11-present.c"

static void expect(uint32_t code) {
    status = UINT32_MAX;
    assert(vtest_uml_present(4) == 0 && status == code);
}
int main(void) {
    struct vtest_input input = {read_request};
    struct vtest_resource table = {99};
    ctx = (struct vtest_context){&input, &table, 7, 11, true, false};
    assert(vtest_uml_present(4) == -EINVAL);
    ctx.uml_present = true;
    assert(vtest_uml_present(3) == -EINVAL);
    xcb_connection_t *c = xcb_connect(NULL, NULL);
    assert(!xcb_connection_has_error(c));
    xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
    for (uint8_t depth = 24; depth <= 32; depth += 8) {
        request[1] = xcb_generate_id(c);
        assert(!xcb_request_check(c, xcb_create_pixmap_checked(c, depth, request[1], root, 37, 5)));
        request[2] = 4097; expect(1);
        request[2] = 36; expect(2);
        info.width = 36; expect(5);
        request[2] = info.width = 37;
        request[0] = 18; expect(2);
        request[0] = 17; info.virgl_format = 0; expect(2);
        info.virgl_format = depth == 24 ? VIRGL_FORMAT_B8G8R8X8_UNORM : VIRGL_FORMAT_B8G8R8A8_UNORM;
        for (int frame = 0; frame < 2; ++frame) {
            color = frame ? 0x00ff00 : 0xff0000;
            expect(0);
            xcb_get_image_reply_t *img = xcb_get_image_reply(c, xcb_get_image(c,
                XCB_IMAGE_FORMAT_Z_PIXMAP, request[1], 0, 0, 37, 5, UINT32_MAX), NULL);
            assert(img && xcb_get_image_data_length(img) == 37 * 5 * 4);
            const uint32_t *pixels = (const uint32_t *)xcb_get_image_data(img);
            for (int i = 0; i < 37 * 5; ++i) assert((pixels[i] & 0xffffff) == color + i);
            free(img);
        }
        assert(!xcb_request_check(c, xcb_free_pixmap_checked(c, request[1])));
        expect(4);
    }
    assert(transfers == 4);
    xcb_disconnect(c);
    return 0;
}
