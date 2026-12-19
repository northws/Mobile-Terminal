#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { WORKERS = 4, KERNEL_STEPS = 12000, USER_STEPS = 160000, PI_STEPS = 350 };
static int cpus[WORKERS];
static size_t page_size;
static _Atomic uint32_t unused_word;

static void require(bool success, const char *action)
{
    if (!success) {
        fprintf(stderr, "FAIL futex %s errno=%d\n", action, errno);
        _exit(1);
    }
}

static void pin(int index)
{
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(cpus[index], &mask);
    require(!sched_setaffinity(0, sizeof(mask), &mask), "placement");
}

static long wake_op(_Atomic uint32_t *word, bool shared, uint32_t operation)
{
    return syscall(SYS_futex, &unused_word, FUTEX_WAKE_OP | (shared ? 0 : FUTEX_PRIVATE_FLAG),
                   0, 1, word, operation);
}

static void wait_child(pid_t child)
{
    int status;
    require(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "child exit");
}

struct counter_worker {
    _Atomic uint32_t *word;
    pthread_barrier_t *ready;
    int index;
    bool shared;
};

static void *count(void *arg)
{
    struct counter_worker *worker = arg;
    pin(worker->index);
    int status = pthread_barrier_wait(worker->ready);
    require(status == 0 || status == PTHREAD_BARRIER_SERIAL_THREAD, "counter barrier");
    if (worker->index < 2) {
        uint32_t operation = FUTEX_OP(FUTEX_OP_ADD, 1, FUTEX_OP_CMP_EQ, 0);
        for (int step = 0; step < KERNEL_STEPS; step++)
            require(wake_op(worker->word, worker->shared, operation) == 0, "WAKE_OP increment");
    } else {
        for (int step = 0; step < USER_STEPS; step++)
            atomic_fetch_add_explicit(worker->word, 1, memory_order_relaxed);
    }
    return NULL;
}

static void test_count(bool shared, bool alias)
{
    int fd = -1;
    int flags = shared || alias ? MAP_SHARED : MAP_PRIVATE;
    if (alias) {
        fd = memfd_create("futex-test", MFD_CLOEXEC);
        require(fd >= 0 && !ftruncate(fd, page_size), "memfd");
    } else {
        flags |= MAP_ANONYMOUS;
    }
    _Atomic uint32_t *word = mmap(NULL, page_size, PROT_READ | PROT_WRITE, flags, fd, 0);
    require(word != MAP_FAILED, "map counter");
    _Atomic uint32_t *other = word;
    if (alias) {
        other = mmap(NULL, page_size, PROT_READ | PROT_WRITE, flags, fd, 0);
        require(other != MAP_FAILED && other != word && !close(fd), "map alias");
    } else if (fd >= 0) {
        require(!close(fd), "close mapping descriptor");
    }
    atomic_store(word, 0);
    if (shared)
        atomic_store(&unused_word, 0);
    pthread_barrier_t ready;
    pthread_t threads[WORKERS];
    struct counter_worker spec[WORKERS];
    require(!pthread_barrier_init(&ready, NULL, WORKERS), "counter barrier init");
    for (int index = 0; index < WORKERS; index++) {
        spec[index] = (struct counter_worker){ .word = index % 2 ? other : word,
                                             .ready = &ready, .index = index, .shared = shared };
        require(!pthread_create(&threads[index], NULL, count, &spec[index]), "counter spawn");
    }
    for (int index = 0; index < WORKERS; index++)
        require(!pthread_join(threads[index], NULL), "counter join");
    require(!pthread_barrier_destroy(&ready), "counter barrier destroy");
    uint32_t expected = 2 * (KERNEL_STEPS + USER_STEPS);
    uint32_t actual = atomic_load(word);
    if (actual != expected)
        fprintf(stderr, "counter shared=%d alias=%d expected=%u actual=%u\n", shared, alias, expected, actual);
    require(actual == expected && atomic_load(other) == expected, "lost increment");
    if (alias)
        require(!munmap(other, page_size), "unmap alias");
    require(!munmap(word, page_size), "unmap counter");
}

struct comparison {
    _Atomic uint32_t word;
    _Atomic bool ready;
    int result;
    int error;
};

static void *await_comparison(void *arg)
{
    struct comparison *state = arg;
    struct timespec deadline = { .tv_nsec = 50000000 };
    atomic_store_explicit(&state->ready, true, memory_order_release);
    state->result = syscall(SYS_futex, &state->word, FUTEX_WAIT_PRIVATE, 8, &deadline, NULL, 0);
    state->error = errno;
    return NULL;
}

static void test_comparison(void)
{
    for (int attempt = 0; attempt < 8; attempt++) {
        struct comparison state = { .word = 8 };
        struct timespec queue_delay = { .tv_nsec = 2000000 };
        pthread_t waiter;
        require(!pthread_create(&waiter, NULL, await_comparison, &state), "comparison spawn");
        while (!atomic_load_explicit(&state.ready, memory_order_acquire))
            sched_yield();
        require(!nanosleep(&queue_delay, NULL), "comparison delay");
        long woken = wake_op(&state.word, false, FUTEX_OP(FUTEX_OP_ADD, 1, FUTEX_OP_CMP_EQ, 8));
        require(woken >= 0 && !pthread_join(waiter, NULL), "comparison wake/join");
        require(atomic_load(&state.word) == 9, "comparison value");
        if (woken == 1 && state.result == 0)
            return;
        require(woken == 0 && state.result == -1 && state.error == EAGAIN, "compare old value");
    }
    require(false, "comparison rendezvous");
}

static void test_operations(void)
{
    struct operation {
        unsigned int code;
        unsigned int arg;
        uint32_t value;
    } operations[] = {
        { FUTEX_OP_SET, 7, 7 }, { FUTEX_OP_ADD, 5, 12 }, { FUTEX_OP_OR, 3, 15 },
        { FUTEX_OP_ANDN, 5, 10 }, { FUTEX_OP_XOR, 8, 2 }, { FUTEX_OP_ADD, 0xffd, UINT32_MAX },
        { FUTEX_OP_ADD, 2, 1 },
    };
    _Atomic uint32_t *word = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    require(word != MAP_FAILED, "map operations");
    for (size_t index = 0; index < sizeof(operations) / sizeof(operations[0]); index++) {
        struct operation item = operations[index];
        require(wake_op(word, false, FUTEX_OP(item.code, item.arg, FUTEX_OP_CMP_EQ, 0)) == 0,
                "WAKE_OP operation");
        require(atomic_load(word) == item.value, "WAKE_OP result");
    }
    uint32_t increment = FUTEX_OP(FUTEX_OP_ADD, 1, FUTEX_OP_CMP_EQ, 0);
    pid_t child = fork();
    require(child >= 0, "COW fork");
    if (!child)
        _exit(wake_op(word, false, increment) == 0 && atomic_load(word) == 2 ? 0 : 1);
    wait_child(child);
    require(atomic_load(word) == 1, "COW parent");
    require(!mprotect(word, page_size, PROT_READ), "read-only mapping");
    require(wake_op(word, false, increment) == -1 && errno == EFAULT && atomic_load(word) == 1,
            "read-only WAKE_OP");
    require(!mprotect(word, page_size, PROT_NONE), "inaccessible mapping");
    require(wake_op(word, false, increment) == -1 && errno == EFAULT, "PROT_NONE WAKE_OP");
    require(!munmap(word, page_size), "unmap operations");
    require(wake_op(word, false, increment) == -1 && errno == EFAULT, "unmapped WAKE_OP");
}

static pthread_mutex_t pi_mutex;
static unsigned int pi_counter;

static void *count_pi(void *arg)
{
    int *index = arg;
    pin(*index);
    for (int step = 0; step < PI_STEPS; step++) {
        require(!pthread_mutex_lock(&pi_mutex), "PI lock");
        unsigned int previous = pi_counter;
        require(!sched_yield(), "PI yield");
        pi_counter = previous + 1;
        require(!pthread_mutex_unlock(&pi_mutex), "PI unlock");
    }
    return NULL;
}

static void test_pi(void)
{
    pthread_mutexattr_t attr;
    pthread_t threads[WORKERS];
    int indices[WORKERS];
    require(!pthread_mutexattr_init(&attr) && !pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT) &&
            !pthread_mutex_init(&pi_mutex, &attr) && !pthread_mutexattr_destroy(&attr), "PI init");
    for (int index = 0; index < WORKERS; index++) {
        indices[index] = index;
        require(!pthread_create(&threads[index], NULL, count_pi, &indices[index]), "PI spawn");
    }
    for (int index = 0; index < WORKERS; index++)
        require(!pthread_join(threads[index], NULL), "PI join");
    require(pi_counter == WORKERS * PI_STEPS && !pthread_mutex_destroy(&pi_mutex), "PI count");
}

static void *take_mutex(void *arg)
{
    require(!pthread_mutex_lock(arg), "dying owner lock");
    return NULL;
}

static void test_robust(bool pi, bool shared)
{
    pthread_mutexattr_t attr;
    pthread_mutex_t *mutex = mmap(NULL, page_size, PROT_READ | PROT_WRITE,
                                  MAP_ANONYMOUS | (shared ? MAP_SHARED : MAP_PRIVATE), -1, 0);
    require(mutex != MAP_FAILED, "map robust mutex");
    require(!pthread_mutexattr_init(&attr) && !pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST),
            "robust attr");
    if (pi)
        require(!pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT), "robust PI attr");
    if (shared)
        require(!pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED), "shared robust attr");
    require(!pthread_mutex_init(mutex, &attr) && !pthread_mutexattr_destroy(&attr), "robust mutex init");
    if (shared) {
        pid_t child = fork();
        require(child >= 0, "robust fork");
        if (!child) {
            take_mutex(mutex);
            _exit(0);
        }
        wait_child(child);
    } else {
        pthread_t owner;
        require(!pthread_create(&owner, NULL, take_mutex, mutex) && !pthread_join(owner, NULL),
                "robust thread exit");
    }
    require(pthread_mutex_lock(mutex) == EOWNERDEAD, "owner-death status");
    require(!pthread_mutex_consistent(mutex) && !pthread_mutex_unlock(mutex), "owner-death recovery");
    require(!pthread_mutex_lock(mutex) && !pthread_mutex_unlock(mutex) && !pthread_mutex_destroy(mutex),
            "recovered mutex");
    require(!munmap(mutex, page_size), "unmap robust mutex");
}

enum { REMAP_PASSES = 64 };
enum remap_phase { PROBING = 1, UNMAPPED, VERIFIED, INSTALLED };

struct remapper {
    _Atomic unsigned int phase;
    void *address;
    size_t length;
};

static unsigned int remap_phase(unsigned int pass, enum remap_phase phase)
{
    return pass * INSTALLED + phase;
}

static void await_remap_phase(struct remapper *state, unsigned int pass, enum remap_phase phase)
{
    while (atomic_load_explicit(&state->phase, memory_order_acquire) != remap_phase(pass, phase))
        sched_yield();
}

static void *remap(void *arg)
{
    struct remapper *state = arg;
    pin(1);
    for (unsigned int pass = 0; pass < REMAP_PASSES; pass++) {
        await_remap_phase(state, pass, PROBING);
        require(!madvise(state->address, state->length, MADV_DONTNEED), "concurrent discard");
        require(!mprotect(state->address, state->length, PROT_NONE), "concurrent protection");
        require(!munmap(state->address, state->length), "concurrent unmap");
        atomic_store_explicit(&state->phase, remap_phase(pass, UNMAPPED), memory_order_release);
        await_remap_phase(state, pass, VERIFIED);
        require(mmap(state->address, state->length, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == state->address,
                "concurrent remap");
        atomic_store_explicit(&state->phase, remap_phase(pass, INSTALLED), memory_order_release);
    }
    return NULL;
}

static void test_remap(void)
{
    size_t length = 2 * 1024 * 1024;
    void *base = mmap(NULL, 2 * length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    require(base != MAP_FAILED, "map changing area");
    void *address = (void *)(((uintptr_t)base + length - 1) & ~(length - 1));
    struct remapper state = { .address = address, .length = length };
    uint32_t increment = FUTEX_OP(FUTEX_OP_ADD, 1, FUTEX_OP_CMP_EQ, 0);
    require(wake_op(address, false, increment) == 0, "initial remap page");
    cpu_set_t allowed;
    require(!sched_getaffinity(0, sizeof(allowed), &allowed), "save remap affinity");
    pin(0);
    pthread_t mapper;
    require(!pthread_create(&mapper, NULL, remap, &state), "spawn remapper");
    unsigned int attempts = 0, unmapped_checks = 0;
    for (unsigned int pass = 0; pass < REMAP_PASSES; pass++) {
        unsigned int phase = remap_phase(pass, PROBING);
        unsigned int burst = 0;
        atomic_store_explicit(&state.phase, phase, memory_order_release);
        do {
            long status = wake_op(address, false, increment);
            bool inaccessible = status == -1 && errno == EFAULT;
            require(status == 0 || inaccessible, "WAKE_OP during remap");
            if (phase == remap_phase(pass, UNMAPPED)) {
                require(inaccessible, "WAKE_OP on unmapped page");
                unmapped_checks++;
                atomic_store_explicit(&state.phase, remap_phase(pass, VERIFIED), memory_order_release);
            }
            attempts++;
            if (++burst == 64) {
                sched_yield();
                burst = 0;
            }
            phase = atomic_load_explicit(&state.phase, memory_order_acquire);
        } while (phase != remap_phase(pass, INSTALLED));
        require(wake_op(address, false, increment) == 0, "WAKE_OP after reinstall");
    }
    require(!pthread_join(mapper, NULL) && !munmap(base, 2 * length), "join remapper");
    require(!sched_setaffinity(0, sizeof(allowed), &allowed), "restore remap affinity");
    require(unmapped_checks == REMAP_PASSES && attempts >= 2 * REMAP_PASSES, "remap coverage");
    printf("futex remap attempts=%u unmapped_checks=%u passes=%u\n", attempts, unmapped_checks, REMAP_PASSES);
}

int main(void)
{
    alarm(60);
    long configured_page = sysconf(_SC_PAGESIZE);
    require(configured_page > 0, "page size");
    page_size = configured_page;
    cpu_set_t allowed;
    require(!sched_getaffinity(0, sizeof(allowed), &allowed), "get affinity");
    int count = 0;
    for (int cpu = 0; cpu < CPU_SETSIZE && count < WORKERS; cpu++)
        if (CPU_ISSET(cpu, &allowed))
            cpus[count++] = cpu;
    require(count > 0, "allowed CPUs");
    for (int index = count; index < WORKERS; index++)
        cpus[index] = cpus[index % count];
    printf("futex cpus=%d page=%zu\n", count, page_size);
    test_count(false, false);
    test_count(true, false);
    test_count(false, true);
    puts("futex atomic private/shared/alias counts PASS");
    test_operations();
    test_comparison();
    test_pi();
    test_robust(false, false);
    test_robust(true, false);
    test_robust(false, true);
    test_robust(true, true);
    puts("futex wake comparison PI robust COW PASS");
    test_remap();
    alarm(0);
    puts("futex PASS");
    return 0;
}
