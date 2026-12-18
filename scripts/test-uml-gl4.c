/* cc -O2 test-uml-gl4.c -lEGL -lGL. Run with EGL_PLATFORM=surfaceless. */
#define GL_GLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <GL/gl.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s failed (EGL=%x GL=%x)\n", \
    __LINE__, #expr, eglGetError(), glGetError()); exit(1); } } while (0)

static const char *version = "#version 430 core\n";
static void attach(GLuint program, GLenum stage, const char *source) {
    GLuint shader = glCreateShader(stage);
    const char *parts[] = {version, source};
    glShaderSource(shader, 2, parts, NULL);
    glCompileShader(shader);
    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        exit(1);
    }
    glAttachShader(program, shader);
    glDeleteShader(shader);
}
static void use(GLuint program) {
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        exit(1);
    }
    glUseProgram(program);
}
/* Check the two extra capabilities with actual sampling and a parameter
 * buffer. An explicit 4.6 request fails if Mesa cannot create the context. */
static void indirect(void) {
    PFNGLMULTIDRAWARRAYSINDIRECTCOUNTPROC draw =
        (PFNGLMULTIDRAWARRAYSINDIRECTCOUNTPROC)eglGetProcAddress("glMultiDrawArraysIndirectCount");
    REQUIRE(draw);
    GLuint p=glCreateProgram();
    attach(p, GL_VERTEX_SHADER, "void main(){vec2 v[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
           "gl_Position=vec4(v[gl_VertexID],0,1);}");
    attach(p, GL_FRAGMENT_SHADER, "layout(binding=0) uniform sampler2D tex;out vec4 c;"
           "void main(){c=texture(tex,vec2(-0.75,0.5));}");
    use(p);
    GLuint tex, buf;
    const GLubyte colors[]={255,0,0,255,0,0,255,255};
    glGenTextures(1,&tex);
    glBindTexture(GL_TEXTURE_2D,tex);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,2,1,0,GL_RGBA,GL_UNSIGNED_BYTE,colors);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_MIRROR_CLAMP_TO_EDGE);
    const GLuint cmd[]={3,1,0,0,0,1};
    glGenBuffers(1,&buf);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER,buf);
    glBindBuffer(GL_PARAMETER_BUFFER,buf);
    glBufferData(GL_DRAW_INDIRECT_BUFFER,sizeof(cmd),cmd,GL_STATIC_DRAW);
    glClearColor(0,1,0,1);
    glClear(GL_COLOR_BUFFER_BIT);
    for (unsigned n=0;n<2;++n) {
        GLubyte pixel[4];
        draw(GL_TRIANGLES,NULL,(4+n)*sizeof(GLuint),1,0);
        glReadPixels(8,8,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
        REQUIRE(glGetError()==GL_NO_ERROR);
        REQUIRE(!pixel[0] && pixel[1]==255*(1-n) && pixel[2]==255*n);
    }
    puts("indirect draw count 0/1 and mirror clamp verified");
    glDeleteBuffers(1,&buf);
    glDeleteTextures(1,&tex);
    glDeleteProgram(p);
}
/* A repeatable Zink upload profile. Each tight RGBA row occupies one page.
 * Check the entire texture after every upload, including unmodified columns. */
static void upload(void) {
    enum { W=1024, H=1024 };
    static GLuint data[H][W], result[H][W];
    GLuint texture;
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,W,H);
    for (unsigned i=0;i<8;i++) {
        unsigned x=i ? 128*i-64 : 0, width=i ? 64 : W;
        for (unsigned y=0;y<H;y++) for (unsigned j=x;j<x+width;j++)
            data[y][j]=0xff000000u | ((j+i*33u)&255) | ((y&255)<<8) | ((19+i)<<16);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,W);
        glTexSubImage2D(GL_TEXTURE_2D,0,x,0,width,H,GL_RGBA,GL_UNSIGNED_BYTE,&data[0][x]);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
        glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,result);
        REQUIRE(glGetError()==GL_NO_ERROR && !memcmp(data,result,sizeof(data)));
    }
    glDeleteTextures(1,&texture);
    puts("Zink texture: one full and seven partial uploads verified");
}
static void readback(void) {
    /* Alternate byte values, including returning to zero. Repeating the
     * first color would let a stale coherent shadow pass this test. */
    struct timespec start,end;
    for (int i=0;i<=50;++i) {
        GLubyte pixel[4];
        glClearColor(i&1,0,1,1);
        glClear(GL_COLOR_BUFFER_BIT);
        glReadPixels(1,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
        REQUIRE(glGetError()==GL_NO_ERROR && pixel[0]==(i&1)*255 && !pixel[1] && pixel[2]==255);
        if (i==0) REQUIRE(!clock_gettime(CLOCK_MONOTONIC,&start));
    }
    REQUIRE(!clock_gettime(CLOCK_MONOTONIC,&end));
    printf("50 readbacks verified in %.3f ms (one warmup)\n",
           1000.0*(end.tv_sec-start.tv_sec)+1e-6*(end.tv_nsec-start.tv_nsec));
}
int main(int argc,char **argv) {
    int profile=argc==2 && !strcmp(argv[1],"upload");
    int measure=profile || (argc==2 && !strcmp(argv[1],"readback"));
    REQUIRE(argc==1 || measure || (argc==2 && !strcmp(argv[1],"4.6")));
    if (argc==2 && !measure) version = "#version 460 core\n";
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    REQUIRE(eglInitialize(d, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLConfig c;
    EGLint n;
    EGLint attrs[] = {EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,
                      EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
    REQUIRE(eglChooseConfig(d, attrs, &c, 1, &n) && n);
    EGLint size[] = {EGL_WIDTH,32,EGL_HEIGHT,32,EGL_NONE};
    EGLSurface s = eglCreatePbufferSurface(d, c, size);
    EGLint core[] = {EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,argc==2 && !measure ? 6 : 3,
                     EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    EGLContext ctx = eglCreateContext(d, c, EGL_NO_CONTEXT, core);
    REQUIRE(ctx && s && eglMakeCurrent(d, s, s, ctx));
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("%s / %s / GLSL %s\n", renderer, glGetString(GL_VERSION), glGetString(GL_SHADING_LANGUAGE_VERSION));
    REQUIRE(!getenv("UML_REQUIRE_ADRENO") || (strstr(renderer,"Adreno") && strstr(renderer,"zink")));
    if (measure) {
        if (profile) upload(); else readback();
        goto done;
    }
    GLuint p = glCreateProgram(), buffer, data[256] = {0};
    attach(p, GL_COMPUTE_SHADER, "layout(local_size_x=16) in; layout(std430,binding=0) buffer B { uint v[]; };"
           "void main(){uint i=gl_GlobalInvocationID.x; v[i]=i*i+17u;}");
    use(p);
    glGenBuffers(1, &buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(data), data, GL_DYNAMIC_READ);
    glDispatchCompute(16, 1, 1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(data), data);
    REQUIRE(glGetError()==GL_NO_ERROR);
    for (GLuint i=0; i<256; ++i) REQUIRE(data[i]==i*i+17);
    puts("compute: 256 SSBO values verified");
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(p);
    p = glCreateProgram();
    attach(p, GL_VERTEX_SHADER, "void main(){vec2 v[3]=vec2[](vec2(-1,-1),vec2(1,-1),vec2(0,1));"
           "gl_Position=vec4(v[gl_VertexID],0,1);}");
    attach(p, GL_TESS_CONTROL_SHADER, "layout(vertices=3) out; void main(){"
           "gl_out[gl_InvocationID].gl_Position=gl_in[gl_InvocationID].gl_Position;"
           "if(gl_InvocationID==0){gl_TessLevelInner[0]=4;for(int i=0;i<3;i++)gl_TessLevelOuter[i]=4;}}");
    attach(p, GL_TESS_EVALUATION_SHADER, "layout(triangles,equal_spacing,ccw) in;void main(){"
           "gl_Position=gl_TessCoord.x*gl_in[0].gl_Position+gl_TessCoord.y*gl_in[1].gl_Position+"
           "gl_TessCoord.z*gl_in[2].gl_Position;}");
    attach(p, GL_FRAGMENT_SHADER, "out vec4 c;void main(){c=vec4(0,1,0,1);}");
    use(p);
    GLuint vao;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glPatchParameteri(GL_PATCH_VERTICES, 3);
    glDrawArrays(GL_PATCHES, 0, 3);
    GLubyte pixels[32][32][4];
    glReadPixels(0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    REQUIRE(glGetError()==GL_NO_ERROR);
    REQUIRE(pixels[16][16][1]==255 && !pixels[16][16][0] && pixels[30][1][0]==255 && !pixels[30][1][1]);
    puts("tessellation: triangle and background verified");
    if (argc==2) indirect();
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(p);
done:
    eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(d, ctx);
    eglDestroySurface(d, s);
    eglTerminate(d);
    return 0;
}
