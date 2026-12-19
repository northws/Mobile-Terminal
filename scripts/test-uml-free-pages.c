#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { ACTIVE = 8 << 20, RELEASE = 64 << 20 };

static void require(int success, const char *operation)
{
    if (!success) {
        fprintf(stderr, "FAIL %s\n", operation);
        exit(1);
    }
}

static unsigned long long reported(void)
{
    unsigned long long bytes, calls, errors;
    FILE *stats = fopen("/proc/uml_reclaim", "r");
    require(stats != NULL, "page reporting unavailable");
    int fields = fscanf(stats, "resident_bytes=%llu calls=%llu errors=%llu", &bytes, &calls, &errors);
    fclose(stats);
    require(fields == 3 && !errors && (!bytes || calls), "page reporting counters");
    return bytes;
}

static void *touch(void *memory)
{
    memset(memory, 0xa5, ACTIVE);
    return NULL;
}

int main(void)
{
    size_t page = getpagesize();
    unsigned char *region = mmap(NULL, 2 * ACTIVE + RELEASE, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    require(region != MAP_FAILED, "allocate");
    unsigned char *discard = region + ACTIVE;
    unsigned char *upper = discard + RELEASE;
    pthread_t worker;
    require(!pthread_create(&worker, NULL, touch, upper), "thread");
    memset(region, 0x5a, ACTIVE);
    require(!pthread_join(worker, NULL), "join");
    for (unsigned trial = 1; trial <= 2; ++trial) {
        memset(discard, 0xc3, RELEASE);
        unsigned long long before = reported();
        require(!madvise(discard, RELEASE, MADV_DONTNEED), "discard");
        unsigned long long after = before;
        for (unsigned retry = 0; retry < 80 && after < before + RELEASE / 4; ++retry) {
            usleep(250000);
            after = reported();
        }
        require(after >= before + RELEASE / 4, "insufficient reported pages");
        for (size_t offset = 0; offset < ACTIVE; ++offset)
            require(region[offset] == 0x5a && upper[offset] == 0xa5, "live data changed");
        for (size_t offset = 0; offset < RELEASE; offset += page)
            require(!discard[offset], "discarded page not zero");
        printf("reclaim_sample trial=%u delta=%llu page=%zu\n", trial, after - before, page);
    }
    require(!munmap(region, 2 * ACTIVE + RELEASE), "unmap");
    puts("reclaim PASS");
    return 0;
}
