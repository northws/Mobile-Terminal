/* Minimal native xdg-shell client. Red above blue, green marker moving right. */
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#define WINDOW_TITLE "VirGL Wayland EGL"
#define WINDOW_APP "uml-egl-window"
#include "uml-window.h"

static void render(struct wl_display *display, struct wl_surface *surface, int count) {
    struct wl_egl_window *window = wl_egl_window_create(surface, WIDTH, HEIGHT);
    REQUIRE(window);
    EGLDisplay d = eglGetDisplay((EGLNativeDisplayType)display);
    REQUIRE(eglInitialize(d, NULL, NULL));
    EGLConfig config;
    EGLint n, attrs[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
    REQUIRE(eglChooseConfig(d, attrs, &config, 1, &n) && n == 1);
    EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext c = eglCreateContext(d, config, EGL_NO_CONTEXT, ctx);
    EGLSurface s = eglCreateWindowSurface(d, config, (EGLNativeWindowType)window, NULL);
    REQUIRE(eglMakeCurrent(d, s, s, c));
    printf("Wayland EGL renderer %s\n", glGetString(GL_RENDERER));
    fflush(stdout);
    glEnable(GL_SCISSOR_TEST);
    int frame = 0;
    while (!closed && (!count || frame < count)) {
        REQUIRE(wl_display_dispatch_pending(display) >= 0);
        glScissor(0, 0, WIDTH, HEIGHT);
        glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT);
        glScissor(0, HEIGHT/2, WIDTH, HEIGHT/2);
        glClearColor(1, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
        glScissor((frame % 110) * 4, HEIGHT/2-24, 40, 48);
        glClearColor(0, 1, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
        REQUIRE(glGetError() == GL_NO_ERROR && eglSwapBuffers(d, s));
        ++frame;
        usleep(30000);
    }
    printf("Wayland EGL swaps %d\n", frame);
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(d, s);
    eglDestroyContext(d, c);
    eglTerminate(d);
    wl_egl_window_destroy(window);
}
