/* Shared xdg-shell lifecycle for the EGL and Vulkan probes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell.h"

#define REQUIRE(cond) do { if (!(cond)) { fprintf(stderr, "Failed: %s\n", #cond); exit(1); } } while (0)
static struct wl_compositor *compositor;
static struct xdg_wm_base *wm;
static int configured, closed;
static void ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener shell = {.ping = ping};
static void bind_global(void *data, struct wl_registry *registry, uint32_t id,
                        const char *name, uint32_t version) {
    (void)data; (void)version;
    if (!strcmp(name, "wl_compositor"))
        compositor = wl_registry_bind(registry, id, &wl_compositor_interface, 1);
    if (!strcmp(name, "xdg_wm_base")) {
        wm = wl_registry_bind(registry, id, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm, &shell, NULL);
    }
}
static void removed(void *data, struct wl_registry *registry, uint32_t id) {
    (void)data; (void)registry; (void)id;
}
static const struct wl_registry_listener globals = {bind_global, removed};
static void configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    (void)data;
    xdg_surface_ack_configure(surface, serial);
    configured = 1;
}
static const struct xdg_surface_listener conf = {configure};
static void resize(void *data, struct xdg_toplevel *top, int32_t w, int32_t h, struct wl_array *states) {
    (void)data; (void)top; (void)w; (void)h; (void)states;
}
static void finish(void *data, struct xdg_toplevel *top) {
    (void)data; (void)top;
    closed = 1;
}
static const struct xdg_toplevel_listener events = {.configure = resize, .close = finish};

static unsigned WIDTH = 480, HEIGHT = 320;
static void render(struct wl_display *, struct wl_surface *, int);
int main(int argc, char **argv) {
    if (argc == 4) {
        WIDTH = atoi(argv[2]);
        HEIGHT = atoi(argv[3]);
        REQUIRE(WIDTH > 0 && WIDTH <= 4096 && HEIGHT > 0 && HEIGHT <= 4096);
    }
    struct wl_display *display = wl_display_connect(NULL);
    REQUIRE(display && !getenv("DISPLAY"));
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &globals, NULL);
    REQUIRE(wl_display_roundtrip(display) >= 0 && compositor && wm);
    struct wl_surface *surface = wl_compositor_create_surface(compositor);
    struct xdg_surface *xdg = xdg_wm_base_get_xdg_surface(wm, surface);
    xdg_surface_add_listener(xdg, &conf, NULL);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xdg);
    xdg_toplevel_add_listener(top, &events, NULL);
    xdg_toplevel_set_title(top, WINDOW_TITLE);
    xdg_toplevel_set_app_id(top, WINDOW_APP);
    wl_surface_commit(surface);
    while (!configured && !closed) REQUIRE(wl_display_dispatch(display) >= 0);
    if (!closed) render(display, surface, argc > 1 ? atoi(argv[1]) : 0);
    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xdg);
    wl_surface_destroy(surface);
    xdg_wm_base_destroy(wm);
    wl_compositor_destroy(compositor);
    wl_registry_destroy(registry);
    wl_display_flush(display);
    wl_display_disconnect(display);
    return 0;
}
