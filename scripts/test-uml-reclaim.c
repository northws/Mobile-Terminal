#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum { BYTES = 32 * 1024 * 1024 };

static void require(int success, const char *name)
{
    if (!success) {
        perror(name);
        exit(1);
    }
}

static uint64_t now_ns(void)
{
    struct timespec value;
    require(!clock_gettime(CLOCK_MONOTONIC, &value), "clock_gettime");
    return (uint64_t)value.tv_sec * 1000000000 + value.tv_nsec;
}

static size_t resident(unsigned char *mapping, size_t page)
{
    unsigned char state[BYTES / 4096];
    size_t count = 0;
    require(!mincore(mapping, BYTES, state), "mincore");
    for (size_t index = 0; index < BYTES / page; ++index)
        count += state[index] & 1;
    return count;
}

int main(void)
{
    const size_t page = getpagesize();
    if (page != 4096 && page != 16384)
        return 2;
    char path[] = "./uml-reclaim-XXXXXX";
    int file = mkstemp(path);
    require(file >= 0, "mkstemp");
    require(!unlink(path), "unlink");
    size_t length = BYTES + 2 * page;
    require(!ftruncate(file, length), "ftruncate");
    unsigned char *whole = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    unsigned char *alias = mmap(NULL, length, PROT_READ, MAP_SHARED, file, 0);
    require(whole != MAP_FAILED && alias != MAP_FAILED, "mmap");
    unsigned char *region = whole + page;
    whole[page - 1] = 17;
    whole[length - page] = 29;
    const size_t chunks[] = { BYTES, page, 65536, 1048576, BYTES };
    for (size_t trial = 0; trial <= 5; ++trial) {
        for (size_t step = 0; step < 5; ++step) {
            size_t mode = (trial + step) % 5;
            size_t chunk = chunks[mode];
            int advice = mode ? MADV_REMOVE : MADV_DONTNEED;
            memset(region, 0x5a, BYTES);
            for (size_t offset = 0; offset < BYTES; offset += page)
                if (alias[page + offset] != 0x5a)
                    return 3;
            size_t before = resident(region, page);
            uint64_t start = now_ns();
            for (size_t offset = 0; offset < BYTES; offset += chunk)
                require(!madvise(region + offset, chunk, advice), "madvise");
            uint64_t elapsed = now_ns() - start;
            size_t after = resident(region, page);
            if (alias[page - 1] != 17 || alias[length - page] != 29)
                return 4;
            for (size_t offset = 0; offset < BYTES; offset += page)
                if (alias[page + offset] != (mode ? 0 : 0x5a))
                    return 5;
            printf("trial=%zu advice=%s chunk=%zu page=%zu before=%zu after=%zu us=%.3f\n",
                   trial, mode ? "remove" : "dontneed", chunk, page, before, after, elapsed / 1000.0);
        }
    }
    require(!munmap(whole, length) && !munmap(alias, length), "munmap");
    require(!close(file), "close");
    return 0;
}
