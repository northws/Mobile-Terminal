#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BLOCK = 512 };
static size_t page_size;
static atomic_int finished;
static atomic_ulong progress;
static volatile unsigned char *shared;

static void require(int ok, const char *operation)
{
    if (!ok) {
        fprintf(stderr, "FAIL map pressure %s\n", operation);
        exit(1);
    }
}

static void *reader(void *alias)
{
    volatile unsigned char *mirror = alias;
    while (!atomic_load(&finished)) {
        require(mirror[0] == 91 && mirror[page_size] == 63, "alias data");
        atomic_fetch_add(&progress, 1);
        usleep(1000);
    }
    return NULL;
}

static void distribution(unsigned char *base, size_t pages)
{
    uint64_t entries[BLOCK], previous = 0;
    size_t runs = 0;
    int info = open("/proc/self/pagemap", O_RDONLY);
    require(info >= 0, "pagemap");
    for (size_t start = 0; start < pages; start += BLOCK) {
        off_t offset = ((uintptr_t)base / page_size + start) * sizeof(entries[0]);
        require(pread(info, entries, sizeof(entries), offset) == sizeof(entries), "read pagemap");
        for (size_t index = 0; index < BLOCK; index++) {
            uint64_t frame = entries[index] & ((1ULL << 55) - 1);
            require((entries[index] >> 63) && frame, "resident PFN");
            runs += (!start && !index) || frame != previous + 1;
            previous = frame;
        }
    }
    close(info);
    printf("map_distribution pages=%zu runs=%zu\n", pages, runs);
}

int main(int argc, char **argv)
{
    setbuf(stdout, NULL);
    int small = argc == 2 && !strcmp(argv[1], "small");
    size_t probes = small ? 6144 : 70000;
    page_size = sysconf(_SC_PAGESIZE);
    require(page_size == 4096 || page_size == 16384, "page size");
    size_t length = (small ? 8UL : 32UL) << 20;
    size_t span = 2 * probes * page_size;
    int file = memfd_create("uml-map-test", MFD_CLOEXEC);
    require(file >= 0 && !ftruncate(file, 2 * page_size), "shared file");
    shared = mmap(NULL, 2 * page_size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    unsigned char *mirror = mmap(NULL, 2 * page_size, PROT_READ, MAP_SHARED, file, 0);
    require(shared != MAP_FAILED && mirror != MAP_FAILED, "shared maps");
    close(file);
    shared[0] = 91;
    shared[page_size] = 63;
    pthread_t worker;
    require(!pthread_create(&worker, NULL, reader, mirror), "start thread");
    unsigned char *data = mmap(NULL, length, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    require(data != MAP_FAILED, "anonymous mapping");
    for (size_t round = 0; round < 3; round++) {
        if (round)
            require(!madvise(data, length, MADV_DONTNEED), "discard");
        for (size_t offset = 0; offset < length; offset += page_size) {
            require(data[offset] == 0, "discarded page");
            data[offset] = 1 + (offset / page_size) % 251;
        }
        distribution(data, length / page_size);
    }
    require(!mprotect(data + page_size, page_size, PROT_NONE), "revoke");
    volatile unsigned char *sparse = mmap(NULL, span, PROT_READ,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    require(sparse != MAP_FAILED, "sparse mapping");
    for (int pass = 0; pass < 2; pass++) {
        unsigned long before = atomic_load(&progress);
        for (size_t index = 0; index < probes; index++) {
            require(!sparse[index * 2 * page_size], "sparse read");
            if (!(index % 128))
                require(shared[0] == 91 && shared[page_size] == 63, "shared refault");
        }
        require(atomic_load(&progress) > before, "thread progress");
        for (size_t offset = 0; offset < length; offset += page_size)
            if (offset != page_size)
                require(data[offset] == 1 + (offset / page_size) % 251, "private refault");
        printf("map_pressure pass=%d pages=%zu page=%zu\n", pass + 1, probes, page_size);
    }
    atomic_store(&finished, 1);
    require(!pthread_join(worker, NULL), "join thread");
    require(!munmap((void *)sparse, span), "unmap sparse");
    pid_t child = fork();
    require(child >= 0, "fork");
    if (!child) {
        data[0] = 7;
        shared[0] = 8;
        _exit(*(volatile unsigned char *)(data + page_size));
    }
    int status;
    require(waitpid(child, &status, 0) == child && WIFSIGNALED(status) &&
            WTERMSIG(status) == SIGSEGV, "PROT_NONE after recycle");
    require(data[0] == 1 && mirror[0] == 8, "COW and alias");
    require(!mprotect(data + page_size, page_size, PROT_READ | PROT_WRITE), "restore");
    require(data[page_size] == 2, "restored content");
    require(!munmap(data, length) && !munmap(mirror, 2 * page_size) &&
            !munmap((void *)shared, 2 * page_size), "unmap");
    puts("map pressure PASS");
    return 0;
}
