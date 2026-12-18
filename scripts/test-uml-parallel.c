#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#ifdef _OPENMP
#include <omp.h>
#endif
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { UNITS = 32, MAX_WORKERS = 8 };
enum method { FORK, PTHREAD, OPENMP };

struct worker {
    int index, width, cpu;
    pid_t pid, tid;
    uint64_t start, end;
};

struct trial {
    pthread_barrier_t ready;
    struct worker workers[MAX_WORKERS];
    uint64_t results[UNITS];
};

static struct trial *shared;
static unsigned steps;
static int use_syscalls;
static size_t resident_bytes, page_size, fresh_pages;
static volatile unsigned char *resident, *fresh;
static int cpus[MAX_WORKERS];
static _Thread_local volatile uint64_t cookie;

static void check(int ok, const char *what) {
    if (!ok) {
        fprintf(stderr, "FAIL %s errno=%d\n", what, errno);
        _exit(1);
    }
}

static uint64_t now(void) {
    struct timespec value;
    check(clock_gettime(CLOCK_MONOTONIC, &value) == 0, "clock");
    return (uint64_t)value.tv_sec * 1000000000 + value.tv_nsec;
}

static uint64_t compute(uint64_t value) {
    if (use_syscalls) {
        pid_t tid = gettid();
        for (unsigned step = 0; step < steps; ++step)
            check(syscall(SYS_gettid) == tid, "syscall identity");
        return value;
    }
    for (unsigned step = 0; step < steps; ++step) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
    }
    return value;
}

static void *run(void *arg) {
    struct worker *worker = arg;
    if (worker->cpu >= 0) {
        cpu_set_t target;
        CPU_ZERO(&target);
        CPU_SET(worker->cpu, &target);
        check(!sched_setaffinity(0, sizeof(target), &target), "affinity");
    }
    worker->pid = getpid();
    worker->tid = gettid();
    cookie = UINT64_C(0xbadc0ffee0000000) + worker->tid;
    int ready = pthread_barrier_wait(&shared->ready);
    check(ready == 0 || ready == PTHREAD_BARRIER_SERIAL_THREAD, "barrier");
    worker->start = now();
    for (int unit = worker->index; unit < UNITS; unit += worker->width) {
        if (fresh_pages) {
            size_t start = (size_t)unit * steps;
            for (size_t page = start; page < start + steps; ++page)
                fresh[page * page_size] = page % 251 + 1;
        }
        shared->results[unit] = compute(unit + 1);
    }
    worker->end = now();
    for (size_t page = worker->index; page < resident_bytes / page_size; page += worker->width)
        check(resident[page * page_size] == (unsigned char)(page % 251 + 1), "replayed page");
    check(worker->cpu < 0 || sched_getcpu() == worker->cpu, "cpu");
    check(cookie == UINT64_C(0xbadc0ffee0000000) + gettid(), "TLS");
    return NULL;
}

static void measure(enum method method, int width, int pin, int round, const uint64_t *reference) {
    static const char *names[] = { "fork", "pthread", "openmp" };
    pthread_t handles[MAX_WORKERS];
    pid_t children[MAX_WORKERS];
    pthread_barrierattr_t attr;
    memset(shared, 0, sizeof(*shared));
    check(!pthread_barrierattr_init(&attr), "barrier attr");
    check(!pthread_barrierattr_setpshared(&attr, PTHREAD_PROCESS_SHARED), "pshared");
    check(!pthread_barrier_init(&shared->ready, &attr, width), "barrier init");
    pthread_barrierattr_destroy(&attr);
    for (int index = 0; index < width; ++index) {
        struct worker *worker = &shared->workers[index];
        worker->index = index;
        worker->width = width;
        worker->cpu = pin ? cpus[index] : -1;
    }
    if (fresh_pages) {
        fresh = mmap(NULL, fresh_pages * page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        check(fresh != MAP_FAILED, "fresh mapping");
    }
    uint64_t begin = now();
#ifdef _OPENMP
    if (method == OPENMP) {
#pragma omp parallel num_threads(width)
        {
            check(omp_get_num_threads() == width, "OpenMP team size");
            run(&shared->workers[omp_get_thread_num()]);
        }
    }
#endif
    for (int index = 0; method != OPENMP && index < width; ++index) {
        struct worker *worker = &shared->workers[index];
        if (method == PTHREAD) {
            check(!pthread_create(&handles[index], NULL, run, worker), "pthread_create");
        } else {
            children[index] = fork();
            check(children[index] >= 0, "fork");
            if (!children[index]) {
                run(worker);
                _exit(0);
            }
        }
    }
    uint64_t first = UINT64_MAX, last = 0;
    for (int index = 0; index < width; ++index) {
        if (method == PTHREAD) {
            check(!pthread_join(handles[index], NULL), "pthread_join");
        } else if (method == FORK) {
            int status;
            check(waitpid(children[index], &status, 0) == children[index] &&
                  WIFEXITED(status) && !WEXITSTATUS(status), "waitpid");
        }
        struct worker *worker = &shared->workers[index];
        check(worker->pid == (method == FORK ? children[index] : getpid()), "address space");
        for (int previous = 0; previous < index; ++previous)
            check(worker->tid != shared->workers[previous].tid, "distinct TIDs");
        if (worker->start < first) first = worker->start;
        if (worker->end > last) last = worker->end;
    }
    uint64_t end = now();
    if (fresh_pages) {
        for (size_t page = 0; page < fresh_pages; ++page)
            check(fresh[page * page_size] == (unsigned char)(page % 251 + 1), "fresh page");
        check(!munmap((void *)fresh, fresh_pages * page_size), "fresh unmap");
    }
    check(!pthread_barrier_destroy(&shared->ready), "barrier destroy");
    check(!memcmp(reference, shared->results, sizeof(shared->results)), "computation");
    printf("sample round=%d type=%s workers=%d pin=%d wall_us=%" PRIu64
           " e2e_us=%" PRIu64 "\n", round, names[method], width,
           pin, (last - first) / 1000, (end - begin) / 1000);
}

static int number(const char *text, int maximum) {
    char *end;
    long value = strtol(text, &end, 10);
    check(end != text && !*end && value > 0 && value <= maximum, "numeric argument");
    return (int)value;
}

static void cold_start(int width, int pin, int round, const uint64_t *reference) {
    pid_t child = fork();
    check(child >= 0, "cold fork");
    if (!child) {
        if (resident_bytes) {
            resident = mmap(NULL, resident_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            check(resident != MAP_FAILED, "resident allocation");
            for (size_t page = 0; page < resident_bytes / page_size; ++page)
                resident[page * page_size] = page % 251 + 1;
        }
        measure(PTHREAD, width, pin, round, reference);
        _exit(0);
    }
    int status;
    check(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status), "cold exit");
}

int main(int argc, char **argv) {
    if ((argc < 5 || argc > 7) || (strcmp(argv[4], "pin") && strcmp(argv[4], "free"))) {
        fprintf(stderr, "usage: %s MAX_WORKERS ROUNDS STEPS_PER_UNIT pin|free [compute|syscall|openmp|fault|cold [MiB]]\n", argv[0]);
        return 2;
    }
    const char *workload = argc >= 6 ? argv[5] : "compute";
    int openmp = !strcmp(workload, "openmp");
    int cold = !strcmp(workload, "cold");
    int fault = !strcmp(workload, "fault");
    use_syscalls = !strcmp(workload, "syscall");
    check(cold || fault || openmp || use_syscalls || !strcmp(workload, "compute"), "unknown workload");
    page_size = sysconf(_SC_PAGESIZE);
    if (argc == 7) {
        check(cold, "resident memory requires cold start");
        resident_bytes = (size_t)number(argv[6], 128) * 1024 * 1024;
    }
#ifdef _OPENMP
    if (openmp) omp_set_dynamic(0);
#else
    check(!openmp, "compile with -fopenmp");
#endif
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (cold) printf("cold resident_bytes=%zu\n", resident_bytes);
    int maximum = number(argv[1], MAX_WORKERS);
    int rounds = number(argv[2], 100);
    steps = number(argv[3], 100000000);
    if (fault) {
        fresh_pages = (size_t)UNITS * steps;
        check(fresh_pages <= 128 * 1024 * 1024 / page_size, "fresh mapping exceeds 128 MiB");
    }
    int pin = !strcmp(argv[4], "pin");
    cpu_set_t allowed;
    check(!sched_getaffinity(0, sizeof(allowed), &allowed), "getaffinity");
    check(CPU_COUNT(&allowed) >= maximum, "insufficient CPUs");
    int count = 0;
    for (int cpu = 0; cpu < CPU_SETSIZE && count < maximum; ++cpu)
        if (CPU_ISSET(cpu, &allowed)) cpus[count++] = cpu;
    shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE,
                  MAP_ANONYMOUS | MAP_SHARED, -1, 0);
    check(shared != MAP_FAILED, "mmap");
    uint64_t reference[UNITS], digest = 0;
    for (int unit = 0; unit < UNITS; ++unit) {
        reference[unit] = compute(unit + 1);
        digest ^= reference[unit];
    }
    printf("parallel online=%ld allowed=%d steps=%" PRIu64 " digest=%016" PRIx64 " page=%ld workload=%s\n",
           sysconf(_SC_NPROCESSORS_ONLN), CPU_COUNT(&allowed), (uint64_t)steps * UNITS, digest,
           sysconf(_SC_PAGESIZE), workload);
    int widths[MAX_WORKERS], size = 0;
    for (int width = 1; width < maximum; width *= 2) widths[size++] = width;
    widths[size++] = maximum;
    for (int round = 0; round <= rounds; ++round) {
        alarm(120);
        for (int index = 0; index < size; ++index) {
            int width = widths[round % 2 ? size - 1 - index : index];
            if (cold) {
                cold_start(width, pin, round, reference);
            } else if (fault) {
                measure(PTHREAD, width, pin, round, reference);
            } else if (openmp) {
                measure(OPENMP, width, pin, round, reference);
            } else {
                measure(round % 2 ? PTHREAD : FORK, width, pin, round, reference);
                measure(round % 2 ? FORK : PTHREAD, width, pin, round, reference);
            }
        }
    }
    alarm(0);
    munmap(shared, sizeof(*shared));
    puts("parallel PASS");
    return 0;
}
