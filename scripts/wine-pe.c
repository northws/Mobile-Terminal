/* Only preloaded by the ARM64 glibc Box64 guest. Never change Android's
 * native executable mappings. Box64 reads PE sections as emulated x86 data:
 * when the kernel denies EXEC on file-backed pages, retry without EXEC.
 * App-V also requests writable pages when loading Office modules. */
#define _GNU_SOURCE
#include <errno.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

int mprotect(void *addr, size_t len, int prot)
{
    int result = syscall(SYS_mprotect, addr, len, prot);
    if (result == -1 && errno == EACCES && (prot == (PROT_READ | PROT_EXEC)
#ifdef MT_OFFICE
        || prot == (PROT_READ | PROT_WRITE | PROT_EXEC)
#endif
        )) return syscall(SYS_mprotect, addr, len, prot & ~PROT_EXEC);
    return result;
}
