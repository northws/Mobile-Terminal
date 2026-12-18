#define _GNU_SOURCE
#include <errno.h>
#include <fenv.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

enum { THREADS = 12, PAGES = 192, PASSES = 64 };
static size_t page_size;
static int cpus[8], cpu_count;
static _Thread_local volatile unsigned cookie;
static _Thread_local volatile sig_atomic_t delivered;
static _Thread_local void *alt_stack;
static _Thread_local sigjmp_buf recover;
static _Thread_local volatile sig_atomic_t expecting_fault;
static pthread_barrier_t barrier;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned counter;
static volatile unsigned char *region;
static atomic_int request, response;

static void check(int ok, const char *what) {
    if (!ok) {
        fprintf(stderr, "FAIL %s errno=%d\n", what, errno);
        _exit(1);
    }
}

static void bind_cpu(unsigned index) {
    cpu_set_t target;
    CPU_ZERO(&target);
    CPU_SET(cpus[index % cpu_count], &target);
    check(!sched_setaffinity(0, sizeof(target), &target), "migration");
}

static void rendezvous(void) {
    int status = pthread_barrier_wait(&barrier);
    check(!status || status == PTHREAD_BARRIER_SERIAL_THREAD, "barrier");
}

static void signal_handler(int signo) {
    if (signo == SIGSEGV && expecting_fault) {
        expecting_fault = 0;
        siglongjmp(recover, 1);
    }
    if (signo != SIGUSR1 || (uintptr_t)&signo - (uintptr_t)alt_stack >= 65536)
        _exit(70);
    delivered++;
}

static void check_context(void) {
#ifdef __aarch64__
    uint64_t marker = (uint64_t)cookie << 32 | delivered;
    uint64_t sent[] = { marker, ~marker, marker + 7, marker << 3 };
    uint64_t received[4];
    register long number __asm__("x8") = SYS_sched_yield;
    __asm__ volatile("ldp q0, q31, [%[source]]\n"
                     "svc #0\n"
                     "stp q0, q31, [%[target]]"
                     : "+r"(number)
                     : [source] "r"(sent), [target] "r"(received)
                     : "memory", "cc", "x0", "v0", "v31");
    check(!memcmp(sent, received, sizeof(sent)), "FPSIMD");
#else
    sched_yield();
#endif
}

static void *exercise_thread(void *arg) {
    unsigned index = (uintptr_t)arg;
    int rounding = index % 2 ? FE_UPWARD : FE_DOWNWARD;
    unsigned char *memory = mmap(NULL, PAGES * page_size, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(memory != MAP_FAILED, "thread mapping");
    cookie = (unsigned)gettid() ^ 0x5a5a1234;
    alt_stack = malloc(65536);
    stack_t stack = { .ss_sp = alt_stack, .ss_size = 65536 };
    check(alt_stack && !sigaltstack(&stack, NULL), "alt stack");
    check(!fesetround(rounding), "rounding");
    rendezvous();
    for (unsigned page = 0; page < PAGES; ++page)
        memory[page * page_size] = index + page + 1;
    for (unsigned pass = 0; pass < PASSES; ++pass) {
        bind_cpu(index + pass);
        check(!pthread_kill(pthread_self(), SIGUSR1), "pthread_kill");
        check_context();
        check(delivered == (int)pass + 1 && cookie == ((unsigned)gettid() ^ 0x5a5a1234), "signal/TLS");
        check(fegetround() == rounding, "FPCR");
        check(!pthread_mutex_lock(&lock), "mutex lock");
        counter++;
        check(!pthread_mutex_unlock(&lock), "mutex unlock");
        if (!(pass % 8)) {
            unsigned char *slot = memory + pass * page_size;
            rendezvous();
            check(!mprotect(slot, page_size, PROT_READ), "concurrent protect");
            check(*slot == index + pass + 1, "concurrent read");
            check(!mprotect(slot, page_size, PROT_READ | PROT_WRITE), "concurrent unprotect");
            check(!madvise(slot, page_size, MADV_DONTNEED), "concurrent discard");
            check(!*slot, "concurrent refault");
            *slot = index + pass + 1;
        }
    }
    for (unsigned page = 0; page < PAGES; ++page)
        check(memory[page * page_size] == index + page + 1, "page contents");
    check(!munmap(memory, PAGES * page_size), "thread unmap");
    stack.ss_flags = SS_DISABLE;
    check(!sigaltstack(&stack, NULL), "disable alt stack");
    free(alt_stack);
    return NULL;
}

static void run_threads(void) {
    pthread_t workers[THREADS];
    check(!pthread_barrier_init(&barrier, NULL, THREADS), "barrier init");
    for (uintptr_t index = 0; index < THREADS; ++index)
        check(!pthread_create(&workers[index], NULL, exercise_thread, (void *)index), "create");
    for (int index = 0; index < THREADS; ++index)
        check(!pthread_join(workers[index], NULL), "join");
    check(!pthread_barrier_destroy(&barrier), "barrier destroy");
    check(counter == THREADS * PASSES, "mutex total");
    puts("stress migration TLS FPCR signals mutex PASS");
}

enum { READ = 1, WRITE, READ_FAULT, WRITE_FAULT, ZERO, STOP };

static void faulting_access(int action) {
    if (sigsetjmp(recover, 1)) return;
    expecting_fault = 1;
    if (action == WRITE_FAULT) *region = 19;
    else (void)*region;
    check(0, "stale access permission");
}

static void *reader(void *unused) {
    (void)unused;
    bind_cpu(1);
    for (;;) {
        int action;
        while (!(action = atomic_load_explicit(&request, memory_order_acquire))) {}
        if (action == STOP) return NULL;
        if (action == READ || action == ZERO)
            check(*region == (action == ZERO ? 0 : 17), "stale mapping");
        else if (action == WRITE)
            *region = 23;
        else
            faulting_access(action);
        atomic_store_explicit(&request, 0, memory_order_relaxed);
        atomic_store_explicit(&response, 1, memory_order_release);
    }
}

static void exchange(int action) {
    atomic_store_explicit(&response, 0, memory_order_relaxed);
    atomic_store_explicit(&request, action, memory_order_release);
    while (!atomic_load_explicit(&response, memory_order_acquire)) {}
}

static void wait_clean(pid_t child) {
    int status;
    check(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status), "child exit");
}

static void run_memory(void) {
    pthread_t thread;
    int rw = PROT_READ | PROT_WRITE;
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    size_t span = 2 * 1024 * 1024;
    void *arena = mmap(NULL, 2 * span, rw, flags, -1, 0);
    check(arena != MAP_FAILED, "map");
    void *base = (void *)(((uintptr_t)arena + span - 1) & ~(span - 1));
    region = base;
    bind_cpu(0);
    check(!pthread_create(&thread, NULL, reader, NULL), "reader");
    for (int pass = 0; pass < 16; ++pass) {
        *region = 17;
        exchange(READ);
        check(!mprotect(base, page_size, PROT_READ), "protect read");
        exchange(WRITE_FAULT);
        check(!mprotect(base, page_size, PROT_NONE), "protect none");
        exchange(READ_FAULT);
        check(!mprotect(base, page_size, rw), "unprotect");
        exchange(READ);
        int gate[2];
        check(!pipe(gate), "pipe");
        pid_t child = fork();
        check(child >= 0, "fork");
        if (!child) {
            char byte;
            close(gate[1]);
            _exit(read(gate[0], &byte, 1) == 1 && *region == 17 ? 0 : 2);
        }
        close(gate[0]);
        exchange(WRITE);
        check(*region == 23 && write(gate[1], "!", 1) == 1, "COW parent");
        close(gate[1]);
        wait_clean(child);
        check(!madvise(base, page_size, MADV_DONTNEED), "discard");
        exchange(ZERO);
        check(!munmap(base, page_size), "unmap");
        exchange(READ_FAULT);
        check(mmap(base, page_size, rw, flags | MAP_FIXED, -1, 0) == base, "remap");
        exchange(ZERO);
    }
    for (int pass = 0; pass < 8; ++pass) {
        volatile unsigned char *neighbor = region + page_size;
        *region = 17;
        exchange(READ);
        check(!munmap(base, span), "remove page table");
        check(mmap((void *)neighbor, page_size, rw, flags | MAP_FIXED, -1, 0) == neighbor, "adjacent mapping");
        *neighbor = 17;
        exchange(READ_FAULT);
        check(mremap((void *)neighbor, page_size, page_size, MREMAP_FIXED | MREMAP_MAYMOVE, base) == base,
              "move mapping");
        exchange(READ);
    }
    atomic_store_explicit(&request, STOP, memory_order_release);
    check(!pthread_join(thread, NULL), "reader join");
    check(!munmap(arena, 2 * span), "final unmap");
    puts("stress mprotect COW discard munmap remap page-table replacement PASS");
}

static void *await_loss(void *unused) {
    (void)unused;
    bind_cpu(1);
    rendezvous();
    for (;;) atomic_signal_fence(memory_order_seq_cst);
    return NULL;
}

static void probe_loss(void) {
    pthread_t thread;
    bind_cpu(0);
    check(!pthread_barrier_init(&barrier, NULL, 2), "loss barrier");
    check(!pthread_create(&thread, NULL, await_loss, NULL), "loss thread");
    rendezvous();
    puts("waiting for worker loss");
    for (;;) atomic_signal_fence(memory_order_seq_cst);
}

static void *replace_process(void *arg) {
    char *program = arg;
    execl(program, program, "child", NULL);
    _exit(3);
}

static void run_exec(char *program) {
    for (int pass = 0; pass < 16; ++pass) {
        pid_t child = fork();
        check(child >= 0, "fork for exec");
        if (!child) {
            pthread_t thread;
            check(!pthread_create(&thread, NULL, replace_process, program), "exec thread");
            for (;;) sched_yield();
        }
        wait_clean(child);
    }
    puts("stress nonleader exec PASS");
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "child")) return 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    alarm(60);
    cpu_set_t allowed;
    check(!sched_getaffinity(0, sizeof(allowed), &allowed), "affinity");
    for (int cpu = 0; cpu < CPU_SETSIZE && cpu_count < 8; ++cpu)
        if (CPU_ISSET(cpu, &allowed)) cpus[cpu_count++] = cpu;
    check(cpu_count > 0, "cpus");
    if (argc == 2 && !strcmp(argv[1], "probe-loss")) probe_loss();
    page_size = sysconf(_SC_PAGESIZE);
    printf("stress cpus=%d page=%zu\n", cpu_count, page_size);
    struct sigaction action = { .sa_handler = signal_handler, .sa_flags = SA_ONSTACK };
    sigemptyset(&action.sa_mask);
    check(!sigaction(SIGUSR1, &action, NULL) && !sigaction(SIGSEGV, &action, NULL), "signals");
    run_threads();
    run_memory();
    check(!sched_setaffinity(0, sizeof(allowed), &allowed), "restore CPUs");
    run_exec(argv[0]);
    puts("stress PASS");
    return 0;
}
