/* Opt-in libva 2.17 VLD driver for the UML guest. Only compressed AVC is
 * submitted to Android. The NV12 result belongs to Linux, never Android. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <netinet/tcp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <va/va_backend.h>
#include <va/va_drmcommon.h>

#define SURFACES 48
#define BUFFERS 128
#define MAX_PACKET (4u<<20)
#define INVALID VA_STATUS_ERROR_INVALID_PARAMETER
#define UNSUPPORTED VA_STATUS_ERROR_UNIMPLEMENTED
#define CTX VADriverContextP ctx
#define D ((struct decoder *)ctx->pDriverData)
struct surface { unsigned w,h,bytes; int fd; uint8_t *map; bool ready; };
struct buffer { VABufferType type; unsigned unit,count,capacity; void *data; bool mapped; VAImage layout; };
struct decoder {
    struct surface surfaces[SURFACES];
    struct buffer buffers[BUFFERS];
    unsigned w,h,target,bytes,nslice;
    int socket, udma;
    bool active,have_pic,have_idr,idr,invalid;
    VAPictureParameterBufferH264 pic;
    VASliceParameterBufferH264 slices[128];
    uint8_t packet[MAX_PACKET];
};
#include "uml-va-avc.h"

static bool transfer(int fd, void *p, size_t n, bool writing) {
    for (uint8_t *b=p; n;) {
        ssize_t r=writing ? send(fd,b,n,MSG_NOSIGNAL) : recv(fd,b,n,0);
        if (r<0 && errno==EINTR) continue;
        if (r<=0) return false;
        b+=r;
        n-=r;
    }
    return true;
}
static bool read_word(int fd,unsigned *out) {
    uint32_t v;
    if (!transfer(fd,&v,sizeof(v),false)) return false;
    *out=ntohl(v);
    return true;
}
static bool open_codec(struct decoder *d) {
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(4052),.sin_addr.s_addr=htonl(0x0a000202)};
    struct timeval t={.tv_sec=5};
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    if (fd<0) return false;
    uint32_t hello[]={htonl(0x554d5631),htonl(8),htonl(d->w),htonl(d->h),htonl(60),htonl(4000000)};
    char name[256];
    unsigned size;
    if (setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&(int){1},sizeof(int)) ||
        setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof(t)) || setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof(t)) ||
        connect(fd,(void *)&addr,sizeof(addr)) || !transfer(fd,hello,sizeof(hello),true) ||
        !read_word(fd,&size) || !size || size>=sizeof(name) || !transfer(fd,name,size,false)) {
        close(fd);
        return false;
    }
    d->socket=fd;
    return true;
}
static bool decode(struct decoder *d,struct surface *s) {
    unsigned pixels=d->w*d->h, size;
    uint32_t n=htonl(d->bytes);
    int fd=d->socket;
    struct iovec vec[]={{&n,sizeof(n)},{d->packet,d->bytes}};
    struct msghdr msg={.msg_iov=vec,.msg_iovlen=2};
    ssize_t sent;
    do sent=sendmsg(fd,&msg,MSG_NOSIGNAL); while (sent<0 && errno==EINTR);
    if (sent<=0) return false;
    if (sent<4 && !transfer(fd,(uint8_t *)&n+sent,4-sent,true)) return false;
    unsigned offset=sent>4 ? (unsigned)sent-4 : 0;
    if ((offset<d->bytes && !transfer(fd,d->packet+offset,d->bytes-offset,true)) ||
        !read_word(fd,&size) || size!=pixels*3/2 || !transfer(fd,s->map,size,false) ||
        !read_word(fd,&size) || size) return false;
    s->ready=true;
    return true;
}
static VAStatus profiles(CTX,VAProfile *out,int *n) {
    *n=1; out[0]=VAProfileH264ConstrainedBaseline;
    return VA_STATUS_SUCCESS;
}
static VAStatus entries(CTX,VAProfile profile,VAEntrypoint *out,int *n) {
    if (profile!=VAProfileH264ConstrainedBaseline) return VA_STATUS_ERROR_UNSUPPORTED_PROFILE;
    *n=1; out[0]=VAEntrypointVLD;
    return VA_STATUS_SUCCESS;
}
static VAStatus attributes(CTX,VAProfile profile,VAEntrypoint entry,VAConfigAttrib *a,int n) {
    if (profile!=VAProfileH264ConstrainedBaseline) return VA_STATUS_ERROR_UNSUPPORTED_PROFILE;
    if (entry!=VAEntrypointVLD) return VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT;
    for (int i=0;i<n;++i) {
        switch (a[i].type) {
        case VAConfigAttribRTFormat: a[i].value=VA_RT_FORMAT_YUV420; break;
        case VAConfigAttribMaxPictureWidth: a[i].value=1920; break;
        case VAConfigAttribMaxPictureHeight: a[i].value=1080; break;
        default: a[i].value=VA_ATTRIB_NOT_SUPPORTED;
        }
    }
    return VA_STATUS_SUCCESS;
}
static VAStatus config(CTX,VAProfile p,VAEntrypoint e,VAConfigAttrib *a,int n,VAConfigID *id) {
    VAStatus rc=attributes(ctx,p,e,NULL,0);
    if (rc) return rc;
    for (int i=0;i<n;++i) {
        if (a[i].type!=VAConfigAttribRTFormat || a[i].value!=VA_RT_FORMAT_YUV420) return VA_STATUS_ERROR_ATTR_NOT_SUPPORTED;
    }
    *id=1;
    return VA_STATUS_SUCCESS;
}
static VAStatus drop_config(CTX, VAConfigID id) { return id==1 ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_INVALID_CONFIG; }
static VAStatus config_info(CTX,VAConfigID id,VAProfile *p,VAEntrypoint *e,VAConfigAttrib *a,int *n) {
    if (id!=1) return VA_STATUS_ERROR_INVALID_CONFIG;
    *p=VAProfileH264ConstrainedBaseline; *e=VAEntrypointVLD; *n=1;
    a->type=VAConfigAttribRTFormat; a->value=VA_RT_FORMAT_YUV420;
    return VA_STATUS_SUCCESS;
}
static VAStatus surface_info(CTX,VAConfigID id,VASurfaceAttrib *a,unsigned *n) {
    if (id!=1) return VA_STATUS_ERROR_INVALID_CONFIG;
    const VASurfaceAttribType types[]={VASurfaceAttribPixelFormat,VASurfaceAttribMinWidth,VASurfaceAttribMinHeight,
        VASurfaceAttribMaxWidth,VASurfaceAttribMaxHeight,VASurfaceAttribMemoryType};
    const int values[]={VA_FOURCC_NV12,64,64,1920,1080,VA_SURFACE_ATTRIB_MEM_TYPE_VA};
    unsigned available=a ? *n : 0;
    *n=sizeof(types)/sizeof(*types);
    if (!a) return VA_STATUS_SUCCESS;
    if (available<*n) return VA_STATUS_ERROR_MAX_NUM_EXCEEDED;
    for (unsigned i=0;i<*n;++i) a[i]=(VASurfaceAttrib){.type=types[i],
        .flags=VA_SURFACE_ATTRIB_GETTABLE|((i==0 || i==5)?VA_SURFACE_ATTRIB_SETTABLE:0),
        .value={.type=VAGenericValueTypeInteger,.value.i=values[i]}};
    return VA_STATUS_SUCCESS;
}
static void free_surface(struct surface *s) {
    if (s->map) { munmap(s->map,s->bytes); close(s->fd); }
    *s=(struct surface){0};
}
static bool dimensions(unsigned w,unsigned h) {
    return w>=64 && w<=1920 && h>=64 && h<=1080 && !((w|h)&1);
}
static VAStatus make_surfaces(CTX,unsigned format,unsigned w,unsigned h,VASurfaceID *ids,unsigned n,
                              VASurfaceAttrib *a,unsigned count) {
    if (format!=VA_RT_FORMAT_YUV420 || !dimensions(w,h) || !ids || !n || n>=SURFACES) return INVALID;
    for (unsigned i=0;i<count;++i) {
        if (!(a[i].flags&VA_SURFACE_ATTRIB_SETTABLE)) continue;
        if (a[i].value.type!=VAGenericValueTypeInteger ||
            (a[i].type!=VASurfaceAttribPixelFormat && a[i].type!=VASurfaceAttribMemoryType &&
             a[i].type!=VASurfaceAttribUsageHint)) return VA_STATUS_ERROR_ATTR_NOT_SUPPORTED;
        if ((a[i].type==VASurfaceAttribPixelFormat && a[i].value.value.i!=VA_FOURCC_NV12) ||
            (a[i].type==VASurfaceAttribMemoryType && a[i].value.value.i!=VA_SURFACE_ATTRIB_MEM_TYPE_VA)) return VA_STATUS_ERROR_ATTR_NOT_SUPPORTED;
    }
    unsigned done=0, mask=(unsigned)getpagesize()-1, bytes=(w*h*3/2+mask)&~mask;
    for (unsigned i=1;i<SURFACES && done<n;++i) {
        struct surface *s=&D->surfaces[i];
        if (s->map) continue;
        int fd=memfd_create("uml-va",MFD_CLOEXEC|MFD_ALLOW_SEALING);
        if (fd<0) break;
        if (ftruncate(fd,bytes) || fcntl(fd,F_ADD_SEALS,F_SEAL_SHRINK|F_SEAL_GROW)) { close(fd); break; }
        void *map=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
        if (map==MAP_FAILED) { close(fd); break; }
        *s=(struct surface){.fd=fd,.map=map,.bytes=bytes,.w=w,.h=h};
        ids[done++]=i;
    }
    if (done==n) return VA_STATUS_SUCCESS;
    while (done) free_surface(&D->surfaces[ids[--done]]);
    return VA_STATUS_ERROR_ALLOCATION_FAILED;
}
static VAStatus legacy_surfaces(CTX,int w,int h,int format,int n,VASurfaceID *ids) {
    return make_surfaces(ctx,format,w,h,ids,n,NULL,0);
}
static VAStatus drop_surfaces(CTX,VASurfaceID *ids,int n) {
    for (int i=0;i<n;++i) {
        if (ids[i]>=SURFACES || !D->surfaces[ids[i]].map || D->target==ids[i]) return VA_STATUS_ERROR_INVALID_SURFACE;
        free_surface(&D->surfaces[ids[i]]);
    }
    return VA_STATUS_SUCCESS;
}
static VAStatus create_context(CTX,VAConfigID id,int w,int h,int flags,VASurfaceID *ids,int n,VAContextID *out) {
    if (id!=1 || !dimensions(w,h) || D->active) return INVALID;
    D->w=w; D->h=h;
    if (!open_codec(D)) return VA_STATUS_ERROR_OPERATION_FAILED;
    D->active=true; *out=1;
    return VA_STATUS_SUCCESS;
}
static VAStatus destroy_context(CTX,VAContextID id) {
    if (!D->active || id!=1) return VA_STATUS_ERROR_INVALID_CONTEXT;
    if (D->socket>=0) close(D->socket);
    D->socket=-1; D->active=false; D->have_idr=false; D->target=0;
    return VA_STATUS_SUCCESS;
}
static VAStatus alloc_buffer(CTX,VAContextID id,VABufferType type,unsigned unit,unsigned n,void *data,VABufferID *out) {
    if (!unit || !n || n>MAX_PACKET/unit) return INVALID;
    for (unsigned i=1;i<BUFFERS;++i) {
        struct buffer *b=&D->buffers[i];
        if (b->data) continue;
        void *mem=calloc(n,unit);
        if (!mem) break;
        if (data) memcpy(mem,data,n*unit);
        *b=(struct buffer){.type=type,.unit=unit,.count=n,.capacity=n,.data=mem};
        *out=i;
        return VA_STATUS_SUCCESS;
    }
    return VA_STATUS_ERROR_ALLOCATION_FAILED;
}
static VAStatus resize(CTX,VABufferID id,unsigned n) {
    if (id>=BUFFERS || !D->buffers[id].data || !n || n>D->buffers[id].capacity) return INVALID;
    D->buffers[id].count=n;
    return VA_STATUS_SUCCESS;
}
static VAStatus map_buffer(CTX,VABufferID id,void **out) {
    if (id>=BUFFERS || !(*out=D->buffers[id].data)) return VA_STATUS_ERROR_INVALID_BUFFER;
    return VA_STATUS_SUCCESS;
}
static VAStatus unmap(CTX,VABufferID id) {
    return id<BUFFERS && D->buffers[id].data ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_INVALID_BUFFER;
}
static VAStatus drop_buffer(CTX,VABufferID id) {
    if (unmap(ctx,id)) return VA_STATUS_ERROR_INVALID_BUFFER;
    if (D->buffers[id].mapped) munmap(D->buffers[id].data,D->buffers[id].unit);
    else free(D->buffers[id].data);
    D->buffers[id]=(struct buffer){0};
    return VA_STATUS_SUCCESS;
}
static VAStatus begin(CTX,VAContextID id,VASurfaceID sid) {
    if (!D->active || id!=1 || D->target) return VA_STATUS_ERROR_INVALID_CONTEXT;
    if (sid>=SURFACES || D->surfaces[sid].w!=D->w || D->surfaces[sid].h!=D->h) return VA_STATUS_ERROR_INVALID_SURFACE;
    D->target=sid; D->surfaces[sid].ready=false; D->bytes=D->nslice=0; D->have_pic=D->idr=D->invalid=false;
    return VA_STATUS_SUCCESS;
}
static bool slices(struct decoder *d,const uint8_t *data,unsigned bytes) {
    if (!d->nslice || !d->have_pic) return false;
    for (unsigned i=0;i<d->nslice;++i) {
        const VASliceParameterBufferH264 *s=&d->slices[i];
        if (s->slice_data_flag || s->slice_data_size<2 || s->slice_data_offset>bytes ||
            s->slice_data_size>bytes-s->slice_data_offset || (s->slice_type!=0 && s->slice_type!=2)) return false;
        const uint8_t *nal=data+s->slice_data_offset;
        unsigned type=nal[0]&31;
        if ((type!=1 && type!=5) || (type==5 && s->slice_type!=2) ||
            (s->slice_type==0 && s->num_ref_idx_l0_active_minus1) ||
            !valid_slice(nal,s->slice_data_size,s,((d->w+15)/16)*((d->h+15)/16))) return false;
        if (!d->bytes) {
            d->idr=type==5;
            if (s->first_mb_in_slice || (d->idr ? !headers(d) : !d->have_idr)) return false;
        } else if (d->idr!=(type==5) || !s->first_mb_in_slice) return false;
        if (!append(d,(uint8_t[]){0,0,0,1},4) || !append(d,nal,s->slice_data_size)) return false;
    }
    d->nslice=0;
    return true;
}
static VAStatus render(CTX,VAContextID id,VABufferID *ids,int n) {
    if (id!=1 || !D->target) return VA_STATUS_ERROR_INVALID_CONTEXT;
    if (D->invalid) return VA_STATUS_ERROR_DECODING_ERROR;
    D->invalid=true;
    for (int i=0;i<n;++i) {
        if (ids[i]>=BUFFERS || !D->buffers[ids[i]].data) return VA_STATUS_ERROR_INVALID_BUFFER;
        struct buffer *b=&D->buffers[ids[i]];
        unsigned bytes=b->unit*b->count;
        switch (b->type) {
        case VAPictureParameterBufferType:
            if (bytes!=sizeof(D->pic) || D->have_pic) return INVALID;
            memcpy(&D->pic,b->data,bytes);
            if (!valid_picture(D)) return VA_STATUS_ERROR_DECODING_ERROR;
            D->have_pic=true; break;
        case VAIQMatrixBufferType: break; /* Baseline uses flat scaling matrices. */
        case VASliceParameterBufferType:
            if (b->unit!=sizeof(*D->slices) || b->count>128-D->nslice) return INVALID;
            memcpy(D->slices+D->nslice,b->data,bytes); D->nslice+=b->count; break;
        case VASliceDataBufferType:
            if (!slices(D,b->data,bytes)) return VA_STATUS_ERROR_DECODING_ERROR;
            break;
        default: return VA_STATUS_ERROR_UNSUPPORTED_BUFFERTYPE;
        }
    }
    D->invalid=false;
    return VA_STATUS_SUCCESS;
}
/* Mode 7 has exactly one reply per request. EOF, an error, or unexpected
 * leftover bytes all require discarding the old stream before the next IDR. */
static bool send_picture(struct decoder *d,struct surface *s,bool (*connect_codec)(struct decoder *)) {
    if (d->socket>=0) {
        uint8_t byte;
        ssize_t n;
        do { n=recv(d->socket,&byte,1,MSG_PEEK|MSG_DONTWAIT); } while (n<0 && errno==EINTR);
        if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK) && decode(d,s)) return true;
        close(d->socket);
        d->socket=-1;
    }
    d->have_idr=false;
    // slices() prepends SPS/PPS only to an IDR. Never replay a dependent
    // picture or retry a second time on the replacement decoder.
    if (!d->idr || !d->have_pic || !connect_codec(d)) return false;
    if (decode(d,s)) return true;
    close(d->socket);
    d->socket=-1;
    return false;
}
static VAStatus end(CTX,VAContextID id) {
    if (id!=1 || !D->target) return VA_STATUS_ERROR_INVALID_CONTEXT;
    struct surface *s=&D->surfaces[D->target];
    D->target=0;
    if (D->invalid || !D->bytes || D->nslice) {
        D->have_idr=false;
        return VA_STATUS_ERROR_DECODING_ERROR;
    }
    if (!send_picture(D,s,open_codec)) return VA_STATUS_ERROR_DECODING_ERROR;
    D->have_idr=true;
    return VA_STATUS_SUCCESS;
}
static VAStatus sync_surface(CTX,VASurfaceID sid) {
    if (sid>=SURFACES || !D->surfaces[sid].map) return VA_STATUS_ERROR_INVALID_SURFACE;
    return D->surfaces[sid].ready ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_DECODING_ERROR;
}
static VAStatus sync_surface2(CTX,VASurfaceID sid,uint64_t timeout) {
    if (sid && D->target==sid) return VA_STATUS_ERROR_TIMEDOUT;
    return sync_surface(ctx,sid);
}
static VAStatus status(CTX,VASurfaceID sid,VASurfaceStatus *out) {
    if (sid>=SURFACES || !D->surfaces[sid].map) return VA_STATUS_ERROR_INVALID_SURFACE;
    *out=D->target==sid ? VASurfaceRendering : VASurfaceReady;
    return VA_STATUS_SUCCESS;
}

static const VAImageFormat nv12={.fourcc=VA_FOURCC_NV12,.byte_order=VA_LSB_FIRST,.bits_per_pixel=12};
static VAStatus formats(CTX,VAImageFormat *out,int *n) {
    out[0]=nv12; *n=1; return VA_STATUS_SUCCESS;
}
static VAStatus create_image(CTX,VAImageFormat *f,int w,int h,VAImage *img) {
    if (!dimensions(w,h) || f->fourcc!=VA_FOURCC_NV12) return VA_STATUS_ERROR_INVALID_IMAGE_FORMAT;
    unsigned bytes=w*h*3/2;
    VABufferID id;
    VAStatus rc=alloc_buffer(ctx,1,VAImageBufferType,bytes,1,NULL,&id);
    if (rc) return rc;
    *img=(VAImage){.image_id=id,.format=nv12,.buf=id,.width=w,.height=h,.data_size=bytes,.num_planes=2,
                   .pitches={w,w},.offsets={0,w*h}};
    D->buffers[id].layout=*img;
    return VA_STATUS_SUCCESS;
}
static VAStatus get_image(CTX,VASurfaceID sid,int x,int y,unsigned w,unsigned h,VAImageID id) {
    if (id>=BUFFERS || D->buffers[id].type!=VAImageBufferType) return VA_STATUS_ERROR_INVALID_IMAGE;
    if (sync_surface(ctx,sid)) return VA_STATUS_ERROR_INVALID_SURFACE;
    struct surface *s=&D->surfaces[sid];
    struct buffer *b=&D->buffers[id];
    const VAImage *layout=&b->layout;
    if (x || y || w!=s->w || h!=s->h || layout->width!=w || layout->height!=h ||
        layout->format.fourcc!=VA_FOURCC_NV12 || layout->num_planes!=2 ||
        layout->pitches[0]!=w || layout->pitches[1]!=w || layout->offsets[0] || layout->offsets[1]!=w*h ||
        layout->data_size!=w*h*3/2 || b->unit!=layout->data_size) return INVALID;
    memcpy(b->data,s->map,layout->data_size);
    return VA_STATUS_SUCCESS;
}
static VAStatus export_surface(CTX,VASurfaceID sid,uint32_t type,uint32_t flags,void *output) {
    if (type!=VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2 || (flags & VA_EXPORT_SURFACE_WRITE_ONLY)) return UNSUPPORTED;
    if ((flags&VA_EXPORT_SURFACE_SEPARATE_LAYERS) && (flags&VA_EXPORT_SURFACE_COMPOSED_LAYERS)) return INVALID;
    if (!output || sync_surface(ctx,sid)) return VA_STATUS_ERROR_INVALID_SURFACE;
    struct surface *s=&D->surfaces[sid];
    if (D->udma<0) D->udma=open("/dev/udmabuf",O_RDWR|O_CLOEXEC);
    if (D->udma<0) return VA_STATUS_ERROR_OPERATION_FAILED;
    struct udmabuf_create create={.memfd=s->fd,.flags=UDMABUF_FLAGS_CLOEXEC,.size=s->bytes};
    int fd=ioctl(D->udma,UDMABUF_CREATE,&create);
    if (fd<0) return VA_STATUS_ERROR_OPERATION_FAILED;
    VADRMPRIMESurfaceDescriptor *out=output;
    *out=(VADRMPRIMESurfaceDescriptor){.fourcc=VA_FOURCC_NV12,.width=s->w,.height=s->h,.num_objects=1,
        .objects={{.fd=fd,.size=s->bytes,.drm_format_modifier=0}},.num_layers=1,
        .layers={{.drm_format=VA_FOURCC_NV12,.num_planes=2,.offset={0,s->w*s->h},.pitch={s->w,s->w}}}};
    if (flags & VA_EXPORT_SURFACE_SEPARATE_LAYERS) {
        out->num_layers=2;
        out->layers[0].drm_format=VA_FOURCC('R','8',' ',' ');
        out->layers[0].num_planes=1;
        out->layers[1].drm_format=VA_FOURCC('G','R','8','8');
        out->layers[1].num_planes=1;
        out->layers[1].offset[0]=s->w*s->h;
        out->layers[1].pitch[0]=s->w;
    }
    return VA_STATUS_SUCCESS;
}
static VAStatus terminate(CTX) {
    if (D->active) destroy_context(ctx,1);
    for (unsigned i=1;i<SURFACES;++i) free_surface(&D->surfaces[i]);
    for (unsigned i=1;i<BUFFERS;++i) if (D->buffers[i].data) drop_buffer(ctx,i);
    if (D->udma>=0) close(D->udma);
    free(D); ctx->pDriverData=NULL;
    return VA_STATUS_SUCCESS;
}
/* libva requires these callbacks even when the profile has no subpictures,
 * direct mapping or X11 drawing support. Keep exact vtable signatures. */
#define STUB(name,...) static VAStatus name(CTX,__VA_ARGS__) { return UNSUPPORTED; }
static VAStatus derive(CTX,VASurfaceID sid,VAImage *img) {
    if (sid>=SURFACES || !D->surfaces[sid].map) return VA_STATUS_ERROR_INVALID_SURFACE;
    struct surface *s=&D->surfaces[sid];
    for (unsigned id=1; id<BUFFERS; ++id) if (!D->buffers[id].data) {
        void *ptr=mmap(NULL,s->bytes,PROT_READ|PROT_WRITE,MAP_SHARED,s->fd,0);
        if (ptr==MAP_FAILED) return VA_STATUS_ERROR_ALLOCATION_FAILED;
        unsigned w=s->w,h=s->h;
        D->buffers[id]=(struct buffer){.type=VAImageBufferType,.unit=w*h*3/2,.count=1,
                                       .capacity=1,.data=ptr,.mapped=true};
        *img=(VAImage){.image_id=id,.format=nv12,.buf=id,.width=w,.height=h,.data_size=w*h*3/2,
                       .num_planes=2,.pitches={w,w},.offsets={0,w*h}};
        D->buffers[id].layout=*img;
        return VA_STATUS_SUCCESS;
    }
    return VA_STATUS_ERROR_ALLOCATION_FAILED;
}
STUB(palette,VAImageID i,unsigned char *p)
STUB(put_image,VASurfaceID s,VAImageID i,int x,int y,unsigned w,unsigned h,int a,int b,unsigned c,unsigned d)
STUB(put_surface,VASurfaceID s,void *drawable,short x,short y,unsigned short w,unsigned short h,short dx,short dy,
     unsigned short dw,unsigned short dh,VARectangle *rect,unsigned n,unsigned flags)
STUB(sub_create,VAImageID i,VASubpictureID *s)
STUB(sub_drop,VASubpictureID s)
STUB(sub_image,VASubpictureID s,VAImageID i)
STUB(sub_key,VASubpictureID s,unsigned a,unsigned b,unsigned c)
STUB(sub_alpha,VASubpictureID s,float a)
STUB(sub_assoc,VASubpictureID s,VASurfaceID *ids,int n,short x,short y,unsigned short w,unsigned short h,
     short dx,short dy,unsigned short dw,unsigned short dh,unsigned flags)
STUB(sub_remove,VASubpictureID s,VASurfaceID *ids,int n)
STUB(display,VADisplayAttribute *a,int n)
static VAStatus sub_formats(CTX,VAImageFormat *out,unsigned *flags,unsigned *n) { *n=0; return VA_STATUS_SUCCESS; }
static VAStatus display_info(CTX,VADisplayAttribute *a,int *n) { *n=0; return VA_STATUS_SUCCESS; }

VAStatus __vaDriverInit_1_17(CTX) {
    ctx->pDriverData=calloc(1,sizeof(struct decoder));
    if (!ctx->pDriverData) return VA_STATUS_ERROR_ALLOCATION_FAILED;
    D->socket=-1;
    D->udma=-1;
    ctx->version_major=1; ctx->version_minor=17;
    ctx->max_profiles=1; ctx->max_entrypoints=1; ctx->max_attributes=3;
    ctx->max_image_formats=1; ctx->max_subpic_formats=1; ctx->max_display_attributes=1;
    ctx->str_vendor="Mobile Terminal UML MediaCodec AVC";
    *ctx->vtable=(struct VADriverVTable){
        .vaTerminate=terminate,.vaQueryConfigProfiles=profiles,.vaQueryConfigEntrypoints=entries,
        .vaGetConfigAttributes=attributes,.vaCreateConfig=config,.vaDestroyConfig=drop_config,
        .vaQueryConfigAttributes=config_info,.vaQuerySurfaceAttributes=surface_info,
        .vaCreateSurfaces=legacy_surfaces,.vaCreateSurfaces2=make_surfaces,.vaDestroySurfaces=drop_surfaces,
        .vaCreateContext=create_context,.vaDestroyContext=destroy_context,.vaCreateBuffer=alloc_buffer,
        .vaBufferSetNumElements=resize,.vaMapBuffer=map_buffer,.vaUnmapBuffer=unmap,.vaDestroyBuffer=drop_buffer,
        .vaBeginPicture=begin,.vaRenderPicture=render,.vaEndPicture=end,.vaSyncSurface=sync_surface,.vaSyncSurface2=sync_surface2,
        .vaQuerySurfaceStatus=status,.vaPutSurface=put_surface,.vaQueryImageFormats=formats,
        .vaCreateImage=create_image,.vaDeriveImage=derive,.vaDestroyImage=drop_buffer,.vaSetImagePalette=palette,
        .vaGetImage=get_image,.vaPutImage=put_image,.vaExportSurfaceHandle=export_surface,
        .vaQuerySubpictureFormats=sub_formats,.vaCreateSubpicture=sub_create,.vaDestroySubpicture=sub_drop,
        .vaSetSubpictureImage=sub_image,.vaSetSubpictureChromakey=sub_key,.vaSetSubpictureGlobalAlpha=sub_alpha,
        .vaAssociateSubpicture=sub_assoc,.vaDeassociateSubpicture=sub_remove,.vaQueryDisplayAttributes=display_info,
        .vaGetDisplayAttributes=display,.vaSetDisplayAttributes=display};
    return VA_STATUS_SUCCESS;
}
