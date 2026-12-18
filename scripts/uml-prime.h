/* Copy between one linear NV12 DMA-BUF and two pitched planes in a mapped
 * Vulkan staging buffer. Call after vaSyncSurface or the producer fence.
 * The caller owns the fd, memory and Vulkan flush/invalidate operations.
 * Linux DMA-BUFs are never passed to Android as native file descriptors. */
#ifndef UML_PRIME_H
#define UML_PRIME_H
#include <errno.h>
#include <linux/dma-buf.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>

struct uml_nv12_layout {
    uint32_t offset[2], pitch[2], bytes;
};
static inline bool uml_nv12_valid(const struct uml_nv12_layout *p, uint32_t w, uint32_t h) {
    if (!p || !w || !h || ((w|h)&1) || w>16384 || h>16384 || p->bytes>(512u<<20)) return false;
    for (unsigned i=0; i<2; ++i) {
        uint64_t end = p->offset[i] + (uint64_t)p->pitch[i]*((h>>i)-1) + w;
        if (p->pitch[i]<w || end>p->bytes || (!i && end>p->offset[1])) return false;
    }
    return true;
}
static inline int uml_prime_sync(int fd, uint64_t flags) {
    struct dma_buf_sync sync = {.flags=flags};
    int rc;
    do { rc=ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync); } while (rc<0 && (errno==EINTR || errno==EAGAIN));
    return rc;
}
static inline int uml_prime_nv12(int fd, const struct uml_nv12_layout *prime,
                                 void *mapped, const struct uml_nv12_layout *stage,
                                 uint32_t w, uint32_t h, bool to_prime) {
    struct stat st;
    if (!mapped || !uml_nv12_valid(prime,w,h) || !uml_nv12_valid(stage,w,h)) { errno=EINVAL; return -1; }
    if (fstat(fd,&st)) return -1;
    if (st.st_size<prime->bytes) { errno=EINVAL; return -1; }
    uint64_t access = to_prime ? DMA_BUF_SYNC_WRITE : DMA_BUF_SYNC_READ;
    uint8_t *base=mmap(NULL,prime->bytes,PROT_READ|(to_prime ? PROT_WRITE : 0),MAP_SHARED,fd,0);
    if (base==MAP_FAILED) return -1;
    int rc=uml_prime_sync(fd,DMA_BUF_SYNC_START|access);
    if (!rc) {
        for (unsigned i=0; i<2; ++i) for (uint32_t y=0; y<(h>>i); ++y) {
            uint8_t *a=base+prime->offset[i]+y*prime->pitch[i];
            uint8_t *b=(uint8_t *)mapped+stage->offset[i]+y*stage->pitch[i];
            if (to_prime) memcpy(a,b,w); else memcpy(b,a,w);
        }
        rc=uml_prime_sync(fd,DMA_BUF_SYNC_END|access);
    }
    int saved=errno;
    munmap(base,prime->bytes);
    errno=saved;
    return rc;
}
#endif
