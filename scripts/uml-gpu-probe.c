// A regular Linux EGL client. No Android APIs or renderer-specific calls.
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(expr) do { if (!(expr)) { \
    fprintf(stderr, "GPU check failed: %s (EGL %#x, GL %#x)\n", #expr, eglGetError(), glGetError()); \
    exit(1); } } while (0)

static GLuint compile(GLenum type, const char *source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    REQUIRE(ok);
    return shader;
}

int main(void) {
    const EGLint config_attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
    const EGLint surface_attrs[] = { EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE };
    const EGLint context_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    REQUIRE(eglInitialize(display, NULL, NULL));
    EGLConfig cfg;
    EGLint count;
    REQUIRE(eglChooseConfig(display, config_attrs, &cfg, 1, &count) && count == 1);
    EGLSurface surface = eglCreatePbufferSurface(display, cfg, surface_attrs);
    EGLContext ctx = eglCreateContext(display, cfg, EGL_NO_CONTEXT, context_attrs);
    REQUIRE(surface != EGL_NO_SURFACE && ctx != EGL_NO_CONTEXT);
    REQUIRE(eglMakeCurrent(display, surface, surface, ctx));
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    REQUIRE(renderer);
    printf("Guest GPU: %s / %s\n", renderer, glGetString(GL_VERSION));
    REQUIRE(strstr(renderer, "virgl") && strstr(renderer, "Adreno"));
    GLuint program = glCreateProgram();
    glAttachShader(program, compile(GL_VERTEX_SHADER,
        "attribute vec2 pos; void main(){gl_Position=vec4(pos,0.0,1.0);}"));
    glAttachShader(program, compile(GL_FRAGMENT_SHADER,
        "precision mediump float; uniform vec3 rgb; void main(){gl_FragColor=vec4(rgb,1.0);}"));
    glBindAttribLocation(program, 0, "pos");
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    REQUIRE(ok);
    glUseProgram(program);
    GLint rgb = glGetUniformLocation(program, "rgb");
    REQUIRE(rgb >= 0);
    const GLfloat triangle[] = { -1, -1, 1, -1, -1, 1 };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, triangle);
    glEnableVertexAttribArray(0);
    glViewport(0, 0, 32, 32);
    glClearColor(0, 0, 1, 1);
    for (int i = 0; i < 2; i++) {
        GLubyte inside[4], outside[4];
        glClear(GL_COLOR_BUFFER_BIT);
        glUniform3f(rgb, i == 0, i == 1, 0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, inside);
        glReadPixels(27, 27, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, outside);
        REQUIRE(glGetError() == GL_NO_ERROR);
        printf("Frame %d: triangle=%u,%u,%u background=%u,%u,%u\n", i,
            inside[0], inside[1], inside[2], outside[0], outside[1], outside[2]);
        REQUIRE(inside[i] > 245 && inside[1-i] < 10 && inside[2] < 10);
        REQUIRE(outside[0] < 10 && outside[1] < 10 && outside[2] > 245);
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, ctx);
    eglDestroySurface(display, surface);
    eglTerminate(display);
    puts("UML GPU shader readback passed.");
    return 0;
}
