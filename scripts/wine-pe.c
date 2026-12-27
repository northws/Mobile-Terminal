/* Only preloaded by the ARM64 glibc Box64 guest. Never change Android's
 * native executable mappings. Box64 reads PE sections as emulated x86 data:
 * when the kernel refuses RX on modified file pages, keep them read-only. */
#define _GNU_SOURCE
#include <errno.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

int mprotect(void *addr, size_t len, int prot)
{
    int result = syscall(SYS_mprotect, addr, len, prot);
    if (result == -1 && errno == EACCES && prot == (PROT_READ | PROT_EXEC))
        return syscall(SYS_mprotect, addr, len, PROT_READ);
    return result;
}
