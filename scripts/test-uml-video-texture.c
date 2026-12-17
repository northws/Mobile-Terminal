/* Actual MediaCodec -> AHB -> virgl texture test. Reuse the uml-media transport.
 * Pixel reads are confined to this test. */
#define main uml_media_cli
#include "uml-media.c"
#undef main
#include <dlfcn.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <endian.h>

static GLuint texture, fbo;
static int (*import_video)(uint32_t,uint32_t,uint32_t,const unsigned char *);
static unsigned sent;
static void gpu_init(unsigned w, unsigned h) {
    const EGLint attrs[] = {EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_NONE};
    const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE };
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config;
    EGLint n;
    if (!eglInitialize(display,NULL,NULL) || !eglChooseConfig(display,attrs,&config,1,&n) || n!=1 ||
        !eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,eglCreateContext(display,config,EGL_NO_CONTEXT,ca)))
        die("EGL context");
    const char *renderer=(const char *)glGetString(GL_RENDERER);
    if (!renderer || !strstr(renderer,"Adreno")) die("no Adreno");
    fprintf(stderr,"GL renderer %s\n",renderer);
    char path[512];
    snprintf(path,sizeof(path),"%s/swrast_dri.so",getenv("LIBGL_DRIVERS_PATH"));
    void *dri=dlopen(path,RTLD_NOW|RTLD_NOLOAD);
    if (!dri || !(import_video=dlsym(dri,"uml_virgl_import_video"))) die("missing DRI import");
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,w,h);
    if (glGetError()) die("texture storage");
}
static void attach(void) {
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
    if (glGetError() || glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) die("texture storage");
}
static void send_picture(unsigned size, unsigned w, unsigned h, unsigned index) {
    uint32_t len=htonl(size);
    transfer(&len,4,1);
    if (size) {
        ++sent;
        uint64_t pts=htobe64(1000000ull*index/24);
        transfer(&pts,8,1);
        transfer(data,size,1);
    }
    while ((len=length())) {
        uint64_t pts;
        uint8_t token[16];
        if (len!=16) die("expected 16-byte frame token");
        transfer(&pts,8,0);
        transfer(token,16,0);
        if (be64toh(pts)!=1000000ull*frames/24) die("reordered PTS");
        int result=import_video(texture,w,h,token);
        if (result) { fprintf(stderr,"import failed %d at %u\n",result,frames);exit(1); }
        if (!frames && !import_video(texture,w,h,token)) die("duplicate token accepted");
        if (!getenv("UML_VIDEO_NO_READBACK")) {
            if (!fbo) attach();
            uint8_t p[4]={0};
            glReadPixels(w/2,h/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p);
            int red=!(frames&1);
            if (glGetError() || p[red?0:2]<180 || p[red?2:0]>65 || p[1]>65 || p[3]!=255) {
                fprintf(stderr,"frame %u RGBA %u %u %u %u\n",frames,p[0],p[1],p[2],p[3]);exit(1);
            }
        }
        ++frames;
    }
}
int main(int argc, char **argv) {
    int reordered=argc==2 && !strcmp(argv[1],"--bframes");
    if (argc!=1 && !reordered) die("usage: uml-video-test [--bframes]");
    unsigned char seen[96]={0};
    unsigned previous=0, inversions=0;
    const unsigned w=1280,h=720;
    gpu_init(w,h);
    if (getenv("UML_VIDEO_PREATTACH")) { attach(); glClear(GL_COLOR_BUFFER_BIT); glFlush(); }
    open_codec(6,w,h,24,1000000);
    /* Input is a big-endian size followed by one complete Annex B AU. */
    uint32_t size;
    while (fread(&size,4,1,stdin)) {
        unsigned index=sent;
        if (reordered) {
            uint32_t display;
            if (fread(&display,4,1,stdin)!=1) die("missing display index");
            index=ntohl(display);
        }
        if (index>=96 || seen[index]++) die("invalid display index");
        if (index<previous) ++inversions;
        previous=index;
        size=ntohl(size);
        if (!size || size>sizeof(data) || fread(data,1,size,stdin)!=size) die("bad input unit");
        send_picture(size,w,h,index);
    }
    unsigned before_eos=frames;
    send_picture(0,w,h,0);
    if (reordered && !inversions) die("missing B pictures");
    printf("out-of-order timestamps=%u frames drained at EOS=%u\n",inversions,frames-before_eos);
    if (sent!=96 || frames!=sent) die("incomplete stream");
    printf("mode6 texture imports=%u duplicate=rejected samples=%u\n",frames,getenv("UML_VIDEO_NO_READBACK")?0:frames);
    close(fd);
    return 0;
}
