/* Standalone Android test. The CPU touches only generated input and verification
 * frames. Production MediaCodec buffers need no CPU-readable gralloc usage. */
#include "uml-video-vulkan.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr,"video-test %s:%d %s\n", \
    __func__,__LINE__,#expr); exit(1); } } while (0)
#define RGBA AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM
#define YUV AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420
#define P010 AHARDWAREBUFFER_FORMAT_YCbCr_P010
enum { WIDTH=128, HEIGHT=80, OUT_WIDTH=74, OUT_HEIGHT=62, FRAMES=120 };

static int luma(int x,int y) { return 18+(x+7*y)%210; }

static void fill(AHardwareBuffer *input,uint32_t fmt)
{
    AHardwareBuffer_Planes planes={0};
    REQUIRE(!AHardwareBuffer_lockPlanes(input,AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN,-1,NULL,&planes));
    REQUIRE(planes.planeCount==(fmt==RGBA ? 1u : 3u));
    for (unsigned i=0;i<planes.planeCount;i++) {
        AHardwareBuffer_Plane p=planes.planes[i];
        unsigned bytes=fmt==RGBA ? 4u : fmt==P010 ? 2u : 1u;
        REQUIRE(p.data && p.pixelStride>=bytes);
        int w=i ? WIDTH/2 : WIDTH,h=i ? HEIGHT/2 : HEIGHT;
        REQUIRE(p.rowStride>=(w-1)*p.pixelStride+bytes);
        for (int y=0;y<h;y++) for (int x=0;x<w;x++) {
            uint8_t *data=(uint8_t *)p.data+y*p.rowStride+x*p.pixelStride;
            /* Constant unequal Cb/Cr catches swapped planes without depending
             * on the device's chroma sample locations or reconstruction. */
            uint8_t sample=i==1 ? 105 : i==2 ? 162 : luma(x,y);
            if (fmt==RGBA) {
                data[0]=sample; data[1]=x; data[2]=y; data[3]=192;
            } else if (fmt==P010) {
                uint16_t v=(uint16_t)sample<<8;
                memcpy(data,&v,sizeof(v));
            } else data[0]=sample;
        }
    }
    REQUIRE(!AHardwareBuffer_unlock(input,NULL));
}

static int channel(float value)
{
    return value<0 ? 0 : value>255 ? 255 : (int)(value+0.5f);
}

static void reference(uint32_t fmt,struct video_vk_key key,int x,int y,int rgb[3])
{
    if (fmt==RGBA) { rgb[0]=luma(x,y); rgb[1]=x; rgb[2]=y; return; }
    float kr,kb;
    switch (key.model) {
    case VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601: kr=0.299f; kb=0.114f; break;
    case VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709: kr=0.2126f; kb=0.0722f; break;
    case VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_2020: kr=0.2627f; kb=0.0593f; break;
    default: fprintf(stderr,"No RGB reference for conversion model %d\n",key.model); exit(77);
    }
    bool limited=key.range==VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;
    float full=fmt==P010 ? 1023.0f/4.0f : 255.0f;
    float lum=(luma(x,y)-(limited ? 16 : 0))*255.0f/(limited ? 219.0f : full);
    float cb=(105-128)*255.0f/(limited ? 224.0f : full);
    float cr=(162-128)*255.0f/(limited ? 224.0f : full);
    float red=2*(1-kr)*cr,blue=2*(1-kb)*cb;
    rgb[0]=channel(lum+red);
    rgb[1]=channel(lum-(kr*red+kb*blue)/(1-kr-kb));
    rgb[2]=channel(lum+blue);
}

static void verify(AHardwareBuffer *output,uint32_t fmt,const uint32_t crop[4],struct video_vk_key key)
{
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(output,&desc);
    uint8_t *pixels=NULL;
    REQUIRE(!AHardwareBuffer_lock(output,AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,-1,NULL,(void **)&pixels));
    int errors=0,tolerance=fmt==RGBA ? 1 : 4;
    for (int y=0;y<OUT_HEIGHT;y++) for (int x=0;x<OUT_WIDTH;x++) {
        uint8_t *rgba=pixels+4*(y*desc.stride+x);
        int rgb[3];
        reference(fmt,key,x+crop[0],y+crop[1],rgb);
        if (abs(rgba[0]-rgb[0])<=tolerance && abs(rgba[1]-rgb[1])<=tolerance &&
            abs(rgba[2]-rgb[2])<=tolerance && rgba[3]==255) continue;
        if (++errors<=4) fprintf(stderr,"(%d,%d) got %u/%u/%u/%u expected %d/%d/%d/255\n",
                                 x,y,rgba[0],rgba[1],rgba[2],rgba[3],rgb[0],rgb[1],rgb[2]);
    }
    REQUIRE(!AHardwareBuffer_unlock(output,NULL));
    REQUIRE(!errors);
}

static void wait_release(int fd)
{
    if (fd == -1) return; /* signaled SYNC_FD payload */
    struct pollfd p={.fd=fd,.events=POLLIN};
    REQUIRE(fd>=0 && poll(&p,1,4000)==1 && (p.revents&POLLIN));
    close(fd);
}

static VkResult VKAPI_CALL fail_export(VkDevice d,const VkSemaphoreGetFdInfoKHR *info,int *fd)
{
    REQUIRE(d && fd && info->handleType==VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT);
    return VK_ERROR_TOO_MANY_OBJECTS;
}

int main(int argc,char **argv)
{
    uint32_t fmt;
    if (argc==2 && !strcmp(argv[1],"rgba")) fmt=RGBA;
    else if (argc==2 && !strcmp(argv[1],"yuv")) fmt=YUV;
    else if (argc==2 && !strcmp(argv[1],"p010")) fmt=P010;
    else { fprintf(stderr,"Usage: %s rgba|yuv|p010\n",argv[0]); return 2; }
    AHardwareBuffer_Desc in={.width=WIDTH,.height=HEIGHT,.layers=1,.format=fmt,
        .usage=AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE|AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN};
    AHardwareBuffer_Desc out={.width=OUT_WIDTH,.height=OUT_HEIGHT,.layers=1,.format=RGBA,
        .usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE|
               AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN};
    if (!AHardwareBuffer_isSupported(&in) || !AHardwareBuffer_isSupported(&out)) return 77;
    AHardwareBuffer *input=NULL,*output=NULL;
    REQUIRE(!AHardwareBuffer_allocate(&in,&input));
    REQUIRE(!AHardwareBuffer_allocate(&out,&output));
    fill(input,fmt);

    const uint32_t crop[]={13,7,OUT_WIDTH,OUT_HEIGHT},other[]={4,1,OUT_WIDTH,OUT_HEIGHT};
    const uint32_t invalid[]={UINT32_MAX,1,OUT_WIDTH,OUT_HEIGHT};
    int fd=-1;
    for (int i=0;i<FRAMES;i++) {
        int next;
        REQUIRE(video_vk_blit(input,output,i%2 ? crop : other,fd,&next));
        fd=next;
    }
    int rejected, copy=fd >= 0 ? dup(fd) : open("/dev/null",O_RDONLY|O_CLOEXEC);
    REQUIRE(copy>=0 && !video_vk_blit(input,output,invalid,copy,&rejected));
    REQUIRE(fcntl(copy,F_GETFD)==-1 && errno==EBADF);
    wait_release(fd);
    struct video_vk_key key=video_vk.key;
    verify(output,fmt,crop,key);

    /* A failed export after vkQueueSubmit must drain before returning -1.
     * Check the new crop immediately, then exercise cold restart. */
    video_vk.export_fd=fail_export;
    REQUIRE(!video_vk_blit(input,output,other,-1,&rejected));
    verify(output,fmt,other,key);
    REQUIRE(video_vk_blit(input,output,crop,-1,&fd));
    wait_release(fd);
    verify(output,fmt,crop,key);
    video_vk_shutdown();
    AHardwareBuffer_release(output);
    AHardwareBuffer_release(input);
    printf("%s: %d chained frames, %d pixels verified, bad crop, failed export and restart passed\n",
           argv[1],FRAMES,3*OUT_WIDTH*OUT_HEIGHT);
    return 0;
}
