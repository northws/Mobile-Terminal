/* FFmpeg 5.1, libva 2.17. See docs/uml-cts.md for the test vector.
 * Compare exported Linux PRIME surfaces to the software decoder. Optionally
 * pass each DMA-BUF to image-test, without inheriting the VA context. */
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext_vaapi.h>
#include <va/va_drmcommon.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include "uml-prime.h"
extern char **environ;
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"line %d failed: %s\n",__LINE__,#x); exit(1); } } while(0)
static enum AVPixelFormat choose(AVCodecContext *ctx, const enum AVPixelFormat *formats) {
    (void)ctx;
    for (; *formats!=AV_PIX_FMT_NONE; ++formats) if (*formats==AV_PIX_FMT_VAAPI) return *formats;
    return AV_PIX_FMT_NONE;
}
static void check_image(char *tool, int fd) {
    posix_spawn_file_actions_t actions;
    REQUIRE(!posix_spawn_file_actions_init(&actions));
    REQUIRE(!posix_spawn_file_actions_adddup2(&actions,fd,3));
    char *args[]={tool,"nv12","320","240",NULL};
    pid_t pid;
    REQUIRE(!posix_spawn(&pid,tool,&actions,NULL,args,environ));
    posix_spawn_file_actions_destroy(&actions);
    int status;
    REQUIRE(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);
}
int main(int argc, char **argv) {
    REQUIRE(argc==3 || argc==4);
    FILE *ref=fopen(argv[2],"rbe");
    REQUIRE(ref);
    AVFormatContext *fmt=NULL;
    REQUIRE(!avformat_open_input(&fmt,argv[1],av_find_input_format("h264"),NULL));
    const AVCodec *codec=avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext *ctx=avcodec_alloc_context3(codec);
    REQUIRE(ctx && codec && !av_hwdevice_ctx_create(&ctx->hw_device_ctx,AV_HWDEVICE_TYPE_VAAPI,"/dev/dri/renderD128",NULL,0));
    AVHWDeviceContext *dev=(void *)ctx->hw_device_ctx->data;
    VADisplay display=((AVVAAPIDeviceContext *)dev->hwctx)->display;
    REQUIRE(strstr(vaQueryVendorString(display),"UML MediaCodec"));
    VAConfigID unsupported;
    REQUIRE(vaCreateConfig(display,VAProfileH264High,VAEntrypointVLD,NULL,0,&unsupported)==VA_STATUS_ERROR_UNSUPPORTED_PROFILE);
    ctx->thread_count=1;
    ctx->get_format=choose;
    REQUIRE(!avcodec_open2(ctx,codec,NULL));
    AVFrame *f=av_frame_alloc();
    AVPacket *pkt=av_packet_alloc();
    REQUIRE(f && pkt);
    // With UML_VA_PAUSE pass two concatenated copies of both fixtures.
    // Pause before a dependent frame, then again before the second IDR.
    unsigned pause=getenv("UML_VA_PAUSE") ? (unsigned)atoi(getenv("UML_VA_PAUSE")) : 0;
    int idr_only=getenv("UML_VA_IDR_ONLY")!=NULL;
    REQUIRE(pause<=90);
    unsigned frames=0;
    if (argc==4) REQUIRE(!setenv("UML_TEST_VA_PRIME","1",1));
    for (;;) {
        int rc=av_read_frame(fmt,pkt);
        REQUIRE(rc==0 || rc==AVERROR_EOF);
        if (pause && !rc && ((!idr_only && frames==1) || frames==12)) {
            REQUIRE(!!(pkt->flags & AV_PKT_FLAG_KEY)==(frames==12));
            printf("pausing %u s before %s at frame %u\n",pause,frames==1 ? "P" : "IDR",frames);
            fflush(stdout);
            sleep(pause);
        }
        REQUIRE(!avcodec_send_packet(ctx,rc ? NULL : pkt));
        av_packet_unref(pkt);
        int status;
        while (!(status=avcodec_receive_frame(ctx,f))) {
            REQUIRE(f->format==AV_PIX_FMT_VAAPI && f->width==320 && f->height==240);
            VASurfaceID sid=(uintptr_t)f->data[3];
            REQUIRE(!vaSyncSurface(display,sid));
            REQUIRE(!vaSyncSurface2(display,sid,0));
            VADRMPRIMESurfaceDescriptor d;
            unsigned separate=frames%2;
            REQUIRE(!vaExportSurfaceHandle(display,sid,VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                VA_EXPORT_SURFACE_READ_ONLY|(separate ? VA_EXPORT_SURFACE_SEPARATE_LAYERS : VA_EXPORT_SURFACE_COMPOSED_LAYERS),&d));
            REQUIRE(d.num_objects==1 && !d.objects[0].drm_format_modifier && d.fourcc==VA_FOURCC_NV12 &&
                    d.width==320 && d.height==240 && d.num_layers==1+separate &&
                    d.layers[0].num_planes==2-separate && !d.layers[0].object_index[0] &&
                    !d.layers[separate].object_index[!separate]);
            if (separate) {
                REQUIRE(d.layers[0].drm_format==VA_FOURCC('R','8',' ',' ') && d.layers[1].num_planes==1);
                REQUIRE(d.layers[1].drm_format==VA_FOURCC('G','R','8','8'));
            } else REQUIRE(d.layers[0].drm_format==VA_FOURCC_NV12);
            struct uml_nv12_layout src={{d.layers[0].offset[0],d.layers[separate].offset[!separate]},
                {d.layers[0].pitch[0],d.layers[separate].pitch[!separate]},d.objects[0].size};
            const struct uml_nv12_layout dst={{0,320*240},{320,320},320*240*3/2};
            uint8_t data[320*240*3/2], expected[sizeof(data)];
            REQUIRE(!memcmp(&src,&dst,offsetof(struct uml_nv12_layout,bytes)));
            if (uml_prime_nv12(d.objects[0].fd,&src,data,&dst,320,240,false)) { perror("PRIME"); return 1; }
            REQUIRE(fread(expected,1,sizeof(data),ref)==sizeof(data) && !memcmp(data,expected,sizeof(data)));
            VAImage img;
            void *pixels=NULL;
            REQUIRE(!vaDeriveImage(display,sid,&img) && !vaMapBuffer(display,img.buf,&pixels));
            REQUIRE(img.data_size==sizeof(data) && !memcmp(data,pixels,sizeof(data)));
            REQUIRE(!vaUnmapBuffer(display,img.buf) && !vaDestroyImage(display,img.image_id));
            if (argc==4) check_image(argv[3],d.objects[0].fd);
            close(d.objects[0].fd);
            av_frame_unref(f);
            ++frames;
        }
        REQUIRE(status==(rc ? AVERROR_EOF : AVERROR(EAGAIN)));
        if (rc) break;
    }
    REQUIRE(frames==(pause ? 24u : 12u) && fgetc(ref)==EOF);
    printf("VA-API: %u NV12 PRIME frames verified%s\n",frames,argc==4 ? " with external Vulkan images" : "");
    av_frame_free(&f);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
    fclose(ref);
    return 0;
}
