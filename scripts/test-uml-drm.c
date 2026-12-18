/* Run as desktop inside UML. VGEM is a guest-only memory provider. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <libdrm/drm.h>
#include <linux/udmabuf.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"line %d: %s (%s)\n",__LINE__,#x,strerror(errno));exit(1); } } while (0)

int main(void) {
    setbuf(stdout,NULL);
    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0);
    char name[16] = {0};
    struct drm_version v = {.name_len=sizeof(name)-1, .name=name};
    CHECK(!ioctl(fd, DRM_IOCTL_VERSION, &v));
    CHECK(!strcmp(name, "vgem"));
    struct drm_syncobj_create s = {0};
    CHECK(!ioctl(fd,DRM_IOCTL_SYNCOBJ_CREATE,&s));
    uint64_t point = 23;
    struct drm_syncobj_timeline_array array = {.handles=(uintptr_t)&s.handle,.points=(uintptr_t)&point,.count_handles=1};
    CHECK(!ioctl(fd,DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL,&array));
    point = 0;
    CHECK(!ioctl(fd,DRM_IOCTL_SYNCOBJ_QUERY,&array) && point == 23);
    struct drm_syncobj_handle sync = {.handle=s.handle,.flags=DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE};
    CHECK(!ioctl(fd,DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD,&sync));
    struct pollfd p = {.fd=sync.fd,.events=POLLIN};
    CHECK(poll(&p,1,1000)==1 && (p.revents&POLLIN));
    close(sync.fd);
    struct drm_syncobj_destroy destroy = {.handle=s.handle};
    CHECK(!ioctl(fd,DRM_IOCTL_SYNCOBJ_DESTROY,&destroy));
    puts("VGEM timeline + sync_file passed");
    int mem = memfd_create("uml-drm-test",MFD_CLOEXEC | MFD_ALLOW_SEALING);
    const size_t size = 256 * 256 * 4;
    CHECK(mem >= 0 && !ftruncate(mem,size) && !fcntl(mem,F_ADD_SEALS,F_SEAL_SHRINK));
    uint32_t *data = mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,mem,0);
    CHECK(data != MAP_FAILED);
    int udma = open("/dev/udmabuf",O_RDWR|O_CLOEXEC);
    CHECK(udma>=0);
    struct udmabuf_create create = {.memfd=mem,.flags=UDMABUF_FLAGS_CLOEXEC,.size=size};
    int dma = ioctl(udma,UDMABUF_CREATE,&create);
    CHECK(dma>=0);
    struct drm_prime_handle obj = {.fd=dma};
    CHECK(!ioctl(fd,DRM_IOCTL_PRIME_FD_TO_HANDLE,&obj));
    obj.flags = DRM_CLOEXEC | DRM_RDWR;
    CHECK(!ioctl(fd,DRM_IOCTL_PRIME_HANDLE_TO_FD,&obj));
    uint32_t *shared = mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,obj.fd,0);
    CHECK(shared!=MAP_FAILED);
    data[1] = 0x11223344;
    shared[size/4-1] = 0x12345678;
    CHECK(shared[1]==0x11223344 && data[size/4-1]==0x12345678);
    puts("udmabuf + PRIME round trip passed");
    struct gbm_device *dev = gbm_create_device(fd);
    CHECK(dev);
    struct gbm_import_fd_data imp = {.fd=dma,.width=256,.height=256,.stride=1024,.format=GBM_FORMAT_XRGB8888};
    struct gbm_bo *bo = gbm_bo_import(dev,GBM_BO_IMPORT_FD,&imp,GBM_BO_USE_LINEAR);
    CHECK(bo);
    CHECK(gbm_bo_get_width(bo)==256 && gbm_bo_get_stride(bo)==1024);
    int exported = gbm_bo_get_fd(bo);
    CHECK(exported>=0);
    close(exported);
    gbm_bo_destroy(bo);
    gbm_device_destroy(dev);
    puts("GBM DMA-BUF import/export passed");
    munmap(shared,size);
    munmap(data,size);
    close(obj.fd); close(dma); close(udma); close(mem); close(fd);
    return 0;
}
