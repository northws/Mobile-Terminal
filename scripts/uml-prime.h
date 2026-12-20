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
        for (unsigned plane=0; plane<2; ++plane) {
            uint8_t *external=base+prime->offset[plane];
            uint8_t *local=(uint8_t *)mapped+stage->offset[plane];
            uint32_t rows=h>>plane;
            if (prime->pitch[plane]==w && stage->pitch[plane]==w) {
                if (to_prime) memcpy(external,local,(size_t)w*rows);
                else memcpy(local,external,(size_t)w*rows);
                continue;
            }
            for (uint32_t row=0; row<rows; ++row) {
                uint8_t *outside=external+(size_t)row*prime->pitch[plane];
                uint8_t *inside=local+(size_t)row*stage->pitch[plane];
                if (to_prime) memcpy(outside,inside,w); else memcpy(inside,outside,w);
            }
        }
        rc=uml_prime_sync(fd,DMA_BUF_SYNC_END|access);
    }
    int saved=errno;
    munmap(base,prime->bytes);
    errno=saved;
    return rc;
}
#endif
