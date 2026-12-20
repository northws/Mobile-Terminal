/* Android-only probe for UMV1's real AImageReader and JNI transfer. EGL
 * produces the frames because some MediaCodec drivers supply no fence.
 * Only the test reads pixels, after Vulkan has returned the release FD. */
#include "uml-video-jni.c"
#include "uml-video-vulkan.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <fcntl.h>
#include <poll.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"%s:%d %s\n",__func__,__LINE__,#expr); exit(1); } } while (0)
enum { WIDTH=128, HEIGHT=80, FRAMES=120 };
struct peer { int fd; AHardwareBuffer *output; bool received[FRAMES]; unsigned merged; };

static void *render(void *arg)
{
    struct peer *peer=arg;
    int previous=-1;
    struct video_registry registry={0};
    unsigned registrations=0;
    for (int i=0; i<FRAMES; ++i) {
        struct video_packet packet;
        uint32_t *crop=packet.crop;
        struct iovec vec={&packet,sizeof(packet)};
        union { struct cmsghdr header; char data[CMSG_SPACE(sizeof(int))]; } rights={0};
        struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=rights.data,.msg_controllen=sizeof(rights)};
        CHECK(recvmsg(peer->fd,&msg,MSG_WAITALL|MSG_CMSG_CLOEXEC)==sizeof(packet));
        registrations += packet.present;
        CHECK(!(msg.msg_flags & MSG_CTRUNC));
        for (int j=0; j<4; ++j) crop[j]=ntohl(crop[j]);
        CHECK(!crop[0] && !crop[1] && crop[2]==WIDTH && crop[3]==HEIGHT);
        int acquire=-1;
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        if (c) {
            CHECK(c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS && c->cmsg_len==CMSG_LEN(sizeof(int)));
            memcpy(&acquire,CMSG_DATA(c),sizeof(acquire));
            CHECK(valid_fence(acquire));
            peer->received[i]=true;
        }
        // As in the VirGL renderer, Vulkan must observe both the producer
        // fence and prior destination use. Here the latter is a Vulkan FD.
        if (previous>=0 && acquire>=0) {
            struct sync_merge_data merge={.name="video-test",.fd2=acquire,.fence=-1};
            CHECK(!ioctl(previous,SYNC_IOC_MERGE,&merge));
            close(previous);
            close(acquire);
            acquire=merge.fence;
            CHECK(valid_fence(acquire));
            ++peer->merged;
        } else if (previous>=0) {
            acquire=previous;
        }
        AHardwareBuffer *input=video_receive(peer->fd,&packet,&registry);
        CHECK(input);
        int release=-1;
        CHECK(video_vk_blit(input,peer->output,crop,acquire,&release));
        CHECK(release>=0 && valid_fence(release));
        unsigned char status=2;
        vec=(struct iovec){&status,1};
        msg.msg_controllen=sizeof(rights);
        c=CMSG_FIRSTHDR(&msg);
        c->cmsg_level=SOL_SOCKET;
        c->cmsg_type=SCM_RIGHTS;
        c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&release,sizeof(release));
        CHECK(sendmsg(peer->fd,&msg,MSG_NOSIGNAL)==1);
        previous=release;
    }
    video_forget(&registry);
    fprintf(stderr,"registrations=%u hits=%u frames=%d%c",registrations,FRAMES-registrations,FRAMES,10);
    CHECK(registrations && registrations < FRAMES);
    if (previous>=0) close(previous);
    return NULL;
}

int main(void)
{
    alarm(60);
    jlong reader=METHOD(createReader)(NULL,NULL,WIDTH,HEIGHT,6);
    ANativeWindow *window=NULL;
    CHECK(reader && AImageReader_getWindow((AImageReader *)(uintptr_t)reader,&window)==AMEDIA_OK);
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    CHECK(eglInitialize(d,NULL,NULL));
    const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLint count;
    EGLConfig config;
    CHECK(eglChooseConfig(d,attrs,&config,1,&count) && count==1);
    const EGLint ctxattrs[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext ctx=eglCreateContext(d,config,EGL_NO_CONTEXT,ctxattrs);
    EGLSurface surface=eglCreateWindowSurface(d,config,window,NULL);
    CHECK(surface && ctx && eglMakeCurrent(d,surface,surface,ctx));
    printf("Producer %s\n",glGetString(GL_RENDERER));
    int sockets[2];
    CHECK(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,sockets));
    struct frame invalid={.acquire=sockets[1]};
    struct video_sender sender={0};
    CHECK(transfer(&invalid,sockets[0],&sender)==-2);
    AHardwareBuffer_Desc desc={.width=WIDTH,.height=HEIGHT,.layers=1,
        .format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE|
               AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN};
    struct peer peer={.fd=sockets[1]};
    CHECK(!AHardwareBuffer_allocate(&desc,&peer.output));
    AHardwareBuffer_describe(peer.output,&desc);
    pthread_t thread;
    CHECK(!pthread_create(&thread,NULL,render,&peer));
    unsigned forwarded=0;
    bool produced[FRAMES];
    for (int i=0; i<FRAMES; ++i) {
        glClearColor(i%2,0,1-i%2,1);
        glClear(GL_COLOR_BUFFER_BIT);
        CHECK(!glGetError() && eglSwapBuffers(d,surface));
        jlong frame=METHOD(acquireFrame)(NULL,NULL,reader,WIDTH,HEIGHT);
        CHECK(frame);
        produced[i]=((struct frame *)(uintptr_t)frame)->acquire>=0;
        jlong result=exchange_frame(frame,sockets[0],&sender);
        int release=(int32_t)result;
        CHECK(release>=0 && valid_fence(release) && (fcntl(release,F_GETFD)&FD_CLOEXEC));
        CHECK((result>>32)==produced[i]);
        forwarded+=produced[i];
        struct pollfd wait={.fd=dup(release),.events=POLLIN};
        METHOD(retireFrame)(NULL,NULL,frame,release);
        CHECK(wait.fd>=0 && poll(&wait,1,4000)==1 && (wait.revents&POLLIN) && valid_fence(wait.fd));
        close(wait.fd);
        uint8_t *pixels=NULL;
        CHECK(!AHardwareBuffer_lock(peer.output,AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,-1,NULL,(void **)&pixels));
        for (int y=0; y<HEIGHT; ++y) for (int x=0; x<WIDTH; ++x) {
            const uint8_t *p=pixels+4*(y*desc.stride+x);
            CHECK(p[0]==255*(i%2) && !p[1] && p[2]==255*(1-i%2) && p[3]==255);
        }
        CHECK(!AHardwareBuffer_unlock(peer.output,NULL));
    }
    CHECK(!pthread_join(thread,NULL));
    for (int i=0; i<FRAMES; ++i) CHECK(peer.received[i]==produced[i]);
    CHECK(peer.merged==forwarded-produced[0]);
    close(sockets[0]);
    close(sockets[1]);
    video_vk_shutdown();
    AHardwareBuffer_release(peer.output);
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroySurface(d,surface);
    eglDestroyContext(d,ctx);
    eglTerminate(d);
    METHOD(deleteReader)(NULL,NULL,reader);
    printf("EGL producer acquire=%u merged=%u release=%d verified_pixels=%d\n",
           forwarded,peer.merged,FRAMES,WIDTH*HEIGHT*FRAMES);
    return forwarded ? 0 : 77;
}
