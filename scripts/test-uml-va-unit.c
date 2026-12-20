/* Host-only test. Compile against the same pinned libva ABI as the guest.
 * No FFmpeg, DRM device, access to a network or Android runtime required. */
#include "uml-va.c"
#include "uml-prime.h"
#include <assert.h>
#include <stdio.h>
#include <sys/wait.h>

static void layouts(void) {
    struct uml_nv12_layout good={{9,10000},{104,106},15200}, p=good;
    assert(uml_nv12_valid(&good,96,96));
    assert(!uml_nv12_valid(&good,95,96));
    p.pitch[0]=95;
    assert(!uml_nv12_valid(&p,96,96));
    p=good; p.offset[1]=1200;
    assert(!uml_nv12_valid(&p,96,96));
    p=good; p.pitch[1]=UINT32_MAX;
    assert(!uml_nv12_valid(&p,96,96));
    p=good; p.bytes=15077;
    assert(!uml_nv12_valid(&p,96,96));
    int fd=memfd_create("ordinary",MFD_CLOEXEC);
    assert(fd>=0 && !ftruncate(fd,good.bytes));
    uint8_t data[15200]={1};
    assert(uml_prime_nv12(fd,&good,data,&good,96,96,false)<0 && errno==ENOTTY && data[0]==1);
    close(fd);
}
static void avc(struct decoder *d) {
    d->w=320; d->h=240;
    d->pic.picture_width_in_mbs_minus1=19;
    d->pic.picture_height_in_mbs_minus1=14;
    d->pic.seq_fields.bits.chroma_format_idc=1;
    d->pic.seq_fields.bits.frame_mbs_only_flag=1;
    d->pic.seq_fields.bits.pic_order_cnt_type=2;
    d->pic.num_ref_frames=2;
    assert(!valid_picture(d));
    d->pic.num_ref_frames=1;
    assert(valid_picture(d));
    d->have_pic=true;
    d->nslice=1;
    d->slices[0]=(VASliceParameterBufferH264){.slice_type=2,.slice_data_size=2,.slice_data_offset=UINT32_MAX};
    const uint8_t idr[]={0x65,0xb8}; /* first_mb=0, type=I, PPS=0 */
    assert(!slices(d,idr,2));
    d->slices[0].slice_data_offset=0;
    assert(!slices(d,(uint8_t[]){0x65,0xb4},2)); /* PPS=1 */
    assert(!slices(d,(uint8_t[]){0xe5,0xb8},2)); /* forbidden_zero_bit */
    assert(slices(d,idr,2) && d->idr && !d->nslice);
    assert(!memcmp(d->packet,"\0\0\0\1\x67",5));
    assert(!memcmp(d->packet+d->bytes-2,idr,2));
    d->bytes=MAX_PACKET-1;
    assert(!append(d,idr,2));
    d->bytes=2;
    memcpy(d->packet,idr,2);
}
static void transport(struct decoder *d,struct surface *s) {
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    pid_t child=fork();
    assert(child>=0);
    if (!child) {
        close(pair[0]);
        uint8_t packet[6];
        assert(transfer(pair[1],packet,sizeof(packet),false));
        assert(!memcmp(packet,"\0\0\0\2\x65\xb8",6));
        uint32_t size=htonl(320*240*3/2);
        assert(transfer(pair[1],&size,1,true));
        assert(transfer(pair[1],(uint8_t *)&size+1,3,true));
        uint8_t plane[320*240];
        memset(plane,1,sizeof(plane));
        assert(transfer(pair[1],plane,sizeof(plane),true));
        for (size_t offset=0;offset<sizeof(plane)/2;offset++) plane[offset]=2+(offset&1);
        assert(transfer(pair[1],plane,sizeof(plane)/2,true));
        size=0;
        assert(transfer(pair[1],&size,4,true));
        close(pair[1]);
        _exit(0);
    }
    close(pair[1]);
    d->socket=pair[0];
    assert(decode(d,s));
    int status;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
    for (unsigned i=0;i<320*240*3/2;++i) assert(s->map[i]==(i<320*240 ? 1 : 2+(i&1)));
}
static void image_copy(CTX,VASurfaceID sid) {
    VAImageFormat f=nv12;
    VAImage img;
    for (int rotate=0;rotate<=1;rotate++) {
        assert(!create_image(ctx,&f,rotate?240:320,rotate?320:240,&img));
        uint8_t *dst=D->buffers[img.buf].data;
        memset(dst,0xa5,img.data_size);
        assert(get_image(ctx,sid,0,0,320,240,img.image_id)==(rotate?INVALID:VA_STATUS_SUCCESS));
        if (!rotate) assert(!memcmp(dst,D->surfaces[sid].map,img.data_size));
        else for (unsigned i=0;i<img.data_size;i++) assert(dst[i]==0xa5);
        assert(!drop_buffer(ctx,img.buf));
    }
    VASurfaceID other;
    assert(!make_surfaces(ctx,VA_RT_FORMAT_YUV420,320,240,&other,1,NULL,0));
    assert(!derive(ctx,other,&img));
    assert(!get_image(ctx,sid,0,0,320,240,img.image_id));
    assert(!memcmp(D->surfaces[sid].map,D->surfaces[other].map,img.data_size));
    D->buffers[img.buf].layout.offsets[1]++;
    assert(get_image(ctx,sid,0,0,320,240,img.image_id)==INVALID);
    assert(!drop_buffer(ctx,img.buf));
}
static int connections;
static pid_t responder;
static bool reconnect(struct decoder *d) {
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    ++connections;
    responder=fork();
    assert(responder>=0);
    if (!responder) {
        close(pair[0]);
        unsigned n;
        uint8_t data[320*240*3/2];
        assert(read_word(pair[1],&n) && n==d->bytes && n<=sizeof(data));
        assert(transfer(pair[1],data,n,false) && !memcmp(data,d->packet,n));
        memset(data,42,sizeof(data));
        n=htonl(sizeof(data));
        assert(transfer(pair[1],&n,4,true) && transfer(pair[1],data,sizeof(data),true));
        n=0;
        assert(transfer(pair[1],&n,4,true));
        _exit(0);
    }
    close(pair[1]);
    d->socket=pair[0];
    return true;
}
static void resume_stream(struct decoder *d,struct surface *s) {
    d->bytes=0;
    d->nslice=1;
    assert(slices(d,(uint8_t[]){0x65,0xb8},2) && d->idr);
    for (int partial=0;partial<2;partial++) {
        int pair[2],status;
        assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
        d->socket=pair[0];
        if (partial) {
            pid_t pid=fork();
            assert(pid>=0);
            if (!pid) {
                close(pair[0]);
                unsigned n;
                uint8_t packet[4096];
                assert(read_word(pair[1],&n) && n<=sizeof(packet) && transfer(pair[1],packet,n,false));
                n=htonl(320*240*3/2);
                assert(transfer(pair[1],&n,4,true) && transfer(pair[1],packet,8,true));
                _exit(0);
            }
        }
        close(pair[1]);
        s->ready=false;
        assert(send_picture(d,s,reconnect) && s->ready && s->map[0]==42 && connections==partial+1);
        assert(waitpid(responder,&status,0)==responder && WIFEXITED(status) && !WEXITSTATUS(status));
        if (partial) assert(wait(&status)>0 && WIFEXITED(status) && !WEXITSTATUS(status));
        close(d->socket); d->socket=-1;
    }
    d->idr=false;
    assert(!send_picture(d,s,reconnect) && connections==2);
}
int main(void) {
    layouts();
    struct VADriverVTable v={0};
    struct VADriverContext driver={.vtable=&v};
    VADriverContextP ctx=&driver;
    assert(!__vaDriverInit_1_17(ctx));
    avc(D);
    VASurfaceID sid;
    assert(make_surfaces(ctx,VA_RT_FORMAT_YUV420,319,240,&sid,1,NULL,0)==INVALID);
    assert(!make_surfaces(ctx,VA_RT_FORMAT_YUV420,320,240,&sid,1,NULL,0));
    transport(D,&D->surfaces[sid]);
    image_copy(ctx,sid);
    VAImage img;
    assert(!v.vaDeriveImage(ctx,sid,&img));
    uint8_t *data;
    assert(!v.vaMapBuffer(ctx,img.buf,(void **)&data) && data[320*240+1]==3);
    assert(!v.vaUnmapBuffer(ctx,img.buf) && !v.vaDestroyImage(ctx,img.image_id));
    D->active=true;
    assert(!begin(ctx,1,sid));
    D->bytes=2;
    assert(end(ctx,1)==VA_STATUS_ERROR_DECODING_ERROR && D->socket==-1 && !D->have_idr);
    D->have_pic=true;
    resume_stream(D,&D->surfaces[sid]);
    assert(!v.vaTerminate(ctx));
    puts("VA-API: AVC bounds, NV12 planes, fragmented response, disconnection and DMA-BUF checks passed");
}
