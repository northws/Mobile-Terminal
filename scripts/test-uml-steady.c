#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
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
#include <time.h>
#include <unistd.h>

enum { UNITS = 96, MAX_WORKERS = 8, MAX_MEMORY_MIB = 128, MAX_PHASES = 4096 };
enum workload { COMPUTE, SYSCALL, PACKED, SPREAD, REVOKE, COLD, MIXED, BARRIER };

struct config {
    enum workload workload;
    unsigned width, rounds, steps;
    int pin, cpus[MAX_WORKERS];
    size_t page, resident_bytes, span, stride;
};

struct worker {
    unsigned index;
    pid_t pid;
    pid_t tid;
    uid_t uid;
    uint64_t first, last;
    uint64_t task_sum;
    _Alignas(64) atomic_uint ack;
};

struct latency {
    uint64_t protect, ack;
};

static struct config config;
static volatile unsigned char *region, *resident;
static pthread_barrier_t ready, finished, phase_done;
static struct worker workers[MAX_WORKERS];
static uint64_t output[UNITS], reference[UNITS];
static struct latency *latencies;
static atomic_uint generation;
static _Thread_local pid_t cookie;
static _Thread_local volatile sig_atomic_t expecting_fault;
static _Thread_local sigjmp_buf recovery;

static void check(int condition, const char *detail) {
    if (!condition) {
        fprintf(stderr, "FAIL steady %s (errno=%d)\n", detail, errno);
        _exit(1);
    }
}

static unsigned number(const char *value, unsigned minimum, unsigned maximum) {
    char *rest;
    unsigned long result = strtoul(value, &rest, 10);
    check(value != rest && !*rest && result >= minimum && result <= maximum, "invalid number");
    return result;
}

static uint64_t now(void) {
    struct timespec value;
    check(!clock_gettime(CLOCK_MONOTONIC, &value), "clock");
    return (uint64_t)value.tv_sec * 1000000000 + value.tv_nsec;
}

static void wait_for_barrier(pthread_barrier_t *barrier) {
    int result = pthread_barrier_wait(barrier);
    check(!result || result == PTHREAD_BARRIER_SERIAL_THREAD, "barrier");
}

static void bind_worker(struct worker *worker) {
    if (config.pin) {
        cpu_set_t target;
        CPU_ZERO(&target);
        CPU_SET(config.cpus[worker->index], &target);
        check(!sched_setaffinity(0, sizeof(target), &target), "pin guest worker");
    }
    worker->pid = getpid();
    worker->tid = gettid();
    worker->uid = getuid();
    cookie = worker->tid;
}

static uint64_t compute(uint64_t value, unsigned steps) {
    for (unsigned step = 0; step < steps; ++step) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
    }
    return value;
}

static uint64_t short_task(unsigned phase, unsigned unit) {
    return compute(phase * UNITS + unit + 1, 32);
}

static void run_barriers(struct worker *worker) {
    uint64_t sum = 0;
    for (unsigned phase = 0; phase < config.steps; ++phase) {
        for (unsigned unit = worker->index; unit < UNITS; unit += config.width)
            sum += short_task(phase, unit);
        wait_for_barrier(&phase_done);
    }
    worker->task_sum = sum;
}

static unsigned char content(size_t unit, size_t page) {
    return (unit + page) % 251 + 1;
}

static void mixed_calls(const struct worker *worker) {
    struct timespec stamp;
    cpu_set_t mask;
    for (unsigned step = 0; step < config.steps; ++step) {
        switch (step % 5) {
        case 0:
            check(syscall(SYS_gettid) == worker->tid, "mixed gettid");
            break;
        case 1:
            check(syscall(SYS_getpid) == worker->pid, "mixed getpid");
            break;
        case 2:
            check(syscall(SYS_getuid) == worker->uid, "mixed getuid");
            break;
        case 3:
            check(!syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &stamp) &&
                  stamp.tv_nsec >= 0 && stamp.tv_nsec < 1000000000, "mixed clock");
            break;
        case 4:
            CPU_ZERO(&mask);
            check(syscall(SYS_sched_getaffinity, 0, sizeof(mask), &mask) > 0 &&
                  CPU_ISSET(config.cpus[worker->index], &mask), "mixed affinity");
            break;
        }
    }
}

static void run_units(struct worker *worker) {
    for (unsigned unit = worker->index; unit < UNITS; unit += config.width) {
        if (config.workload == PACKED || config.workload == SPREAD) {
            volatile unsigned char *block = region + unit * config.stride;
            for (unsigned page = 0; page < config.steps; ++page)
                block[page * config.page] = content(unit, page);
        } else if (config.workload == SYSCALL) {
            for (unsigned step = 0; step < config.steps; ++step)
                check(syscall(SYS_gettid) == worker->tid, "gettid");
        } else if (config.workload == MIXED) {
            mixed_calls(worker);
        } else {
            output[unit] = compute(unit + 1, config.steps);
        }
    }
}

static void fault_handler(int signal_number, siginfo_t *info, void *context) {
    (void)context;
    if (signal_number != SIGSEGV || !expecting_fault || info->si_addr != region)
        _exit(70);
    expecting_fault = 0;
    siglongjmp(recovery, 1);
}

static void probe_access(int denied) {
    if (!denied) {
        check(*region == 37, "restored access");
        return;
    }
    if (sigsetjmp(recovery, 1))
        return;
    expecting_fault = 1;
    (void)*region;
    check(0, "revoked access still readable");
}

static void wait_for_epoch(atomic_uint *word, unsigned target) {
    unsigned spins = 0;
    while (atomic_load_explicit(word, memory_order_acquire) != target) {
        if (++spins == 16384) {
            sched_yield();
            spins = 0;
        }
    }
}

static void run_revocations(struct worker *worker, unsigned round) {
    for (unsigned event = 0; event < config.steps; ++event) {
        unsigned epoch = round * config.steps + event + 1;
        int denied = !(event % 2);
        if (worker->index) {
            wait_for_epoch(&generation, epoch);
            if (worker->index == 1 + event % (config.width - 1))
                probe_access(denied);
            atomic_store_explicit(&worker->ack, epoch, memory_order_release);
        } else {
            uint64_t start = now();
            check(!mprotect((void *)region, config.page, denied ? PROT_NONE : PROT_READ), "mprotect");
            uint64_t protected = now();
            atomic_store_explicit(&generation, epoch, memory_order_release);
            if (config.width == 1)
                probe_access(denied);
            for (unsigned index = 1; index < config.width; ++index)
                wait_for_epoch(&workers[index].ack, epoch);
            latencies[event].protect = protected - start;
            latencies[event].ack = now() - protected;
        }
    }
}

static void *run_worker(void *argument) {
    struct worker *worker = argument;
    bind_worker(worker);
    unsigned rounds = config.workload == COLD ? 1 : config.rounds + 1;
    for (unsigned round = 0; round < rounds; ++round) {
        wait_for_barrier(&ready);
        worker->first = now();
        if (config.workload == REVOKE)
            run_revocations(worker, round);
        else if (config.workload == BARRIER)
            run_barriers(worker);
        else
            run_units(worker);
        worker->last = now();
        if (config.workload == COLD) {
            for (size_t page = worker->index; page < config.resident_bytes / config.page; page += config.width)
                check(resident[page * config.page] == content(0, page), "replayed page");
        }
        check(cookie == gettid(), "thread TLS");
        check(!config.pin || sched_getcpu() == config.cpus[worker->index], "guest CPU");
        wait_for_barrier(&finished);
    }
    return NULL;
}

static volatile unsigned char *allocate(size_t size) {
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    if (config.workload == SPREAD)
        flags |= MAP_NORESERVE;
    void *mapping = mmap(NULL, size, PROT_READ | PROT_WRITE, flags, -1, 0);
    check(mapping != MAP_FAILED, "anonymous mapping");
    return mapping;
}

static void start_workers(pthread_t handles[]) {
    check(!pthread_barrier_init(&ready, NULL, config.width + 1), "start barrier");
    check(!pthread_barrier_init(&finished, NULL, config.width + 1), "finish barrier");
    if (config.workload == BARRIER)
        check(!pthread_barrier_init(&phase_done, NULL, config.width), "phase barrier");
    for (unsigned index = 0; index < config.width; ++index) {
        workers[index].index = index;
        check(!pthread_create(&handles[index], NULL, run_worker, &workers[index]), "pthread_create");
    }
}

static void stop_workers(pthread_t handles[]) {
    for (unsigned index = 0; index < config.width; ++index)
        check(!pthread_join(handles[index], NULL), "pthread_join");
    check(!pthread_barrier_destroy(&ready) && !pthread_barrier_destroy(&finished), "destroy barriers");
    if (config.workload == BARRIER)
        check(!pthread_barrier_destroy(&phase_done), "destroy phase barrier");
}

static void report(unsigned round, uint64_t duration) {
    uint64_t first = UINT64_MAX, last = 0;
    pid_t pid = getpid();
    for (unsigned index = 0; index < config.width; ++index) {
        if (workers[index].first < first)
            first = workers[index].first;
        if (workers[index].last > last)
            last = workers[index].last;
        check(workers[index].pid == pid && workers[index].tid > 0, "shared address space");
        for (unsigned other = 0; other < index; ++other)
            check(workers[index].tid != workers[other].tid, "distinct kernel thread IDs");
        if (config.workload == BARRIER) {
            uint64_t expected = 0;
            for (unsigned unit = index; unit < UNITS; unit += config.width)
                expected += reference[unit];
            check(workers[index].task_sum == expected, "short-task result");
        }
    }
    if (config.workload == COMPUTE || config.workload == COLD)
        check(!memcmp(output, reference, sizeof(output)), "fixed-work result");
    printf("steady_sample round=%u width=%u wall_ns=%" PRIu64 " e2e_ns=%" PRIu64 "\n",
           round, config.width, last - first, duration);
    if (config.workload == REVOKE && round) {
        for (unsigned event = 0; event < config.steps; ++event)
            printf("steady_latency round=%u event=%u action=%s protect_ns=%" PRIu64 " ack_ns=%" PRIu64 "\n",
                   round, event, event % 2 ? "restore" : "revoke", latencies[event].protect, latencies[event].ack);
    }
}

static void cold_trial(unsigned round) {
    pid_t child = fork();
    check(child >= 0, "cold fork");
    if (!child) {
        pthread_t handles[MAX_WORKERS];
        if (config.resident_bytes) {
            resident = allocate(config.resident_bytes);
            for (size_t page = 0; page < config.resident_bytes / config.page; ++page)
                resident[page * config.page] = content(0, page);
        }
        uint64_t start = now();
        start_workers(handles);
        wait_for_barrier(&ready);
        wait_for_barrier(&finished);
        stop_workers(handles);
        report(round, now() - start);
        _exit(0);
    }
    int status;
    check(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status), "cold exit");
}

static void steady_trials(void) {
    pthread_t handles[MAX_WORKERS];
    size_t pages = config.span / config.page;
    unsigned char *residency = pages ? malloc(pages) : NULL;
    check(!pages || residency, "residency allocation");
    start_workers(handles);
    for (unsigned round = 0; round <= config.rounds; ++round) {
        if (config.span && config.workload != REVOKE)
            region = allocate(config.span);
        else if (config.workload == REVOKE)
            check(!mprotect((void *)region, config.page, PROT_READ), "initial protection");
        uint64_t start = now();
        wait_for_barrier(&ready);
        wait_for_barrier(&finished);
        uint64_t duration = now() - start;
        report(round, duration);
        if (config.span && config.workload != REVOKE) {
            check(!mincore((void *)region, config.span, residency), "residency check");
            size_t present = 0;
            for (size_t page = 0; page < pages; ++page)
                present += residency[page] & 1;
            check(present >= (size_t)UNITS * config.steps, "missing resident pages");
            printf("steady_pages round=%u written=%zu present=%zu\n", round, (size_t)UNITS * config.steps, present);
            for (unsigned unit = 0; unit < UNITS; ++unit)
                for (unsigned page = 0; page < config.steps; ++page)
                    check(region[unit * config.stride + page * config.page] == content(unit, page), "faulted page content");
            check(!munmap((void *)region, config.span), "unmap trial");
        }
    }
    stop_workers(handles);
    free(residency);
}

int main(int argc, char **argv) {
    static const char *const names[] = { "compute", "syscall", "packed", "spread", "revoke", "cold", "mixed", "barrier" };
    if (argc < 6 || argc > 7) {
        fprintf(stderr, "usage: %s WORKLOAD WIDTH ROUNDS STEPS free|pin [RESIDENT_MIB]\n", argv[0]);
        return 2;
    }
    unsigned kind = 0;
    while (kind < sizeof(names) / sizeof(names[0]) && strcmp(argv[1], names[kind]))
        ++kind;
    check(kind < sizeof(names) / sizeof(names[0]), "unknown workload");
    config.workload = kind;
    config.width = number(argv[2], 1, MAX_WORKERS);
    check(UNITS % config.width == 0, "96 work units must divide evenly across workers");
    config.rounds = number(argv[3], 1, 100);
    config.steps = number(argv[4], 1, config.workload == BARRIER ? MAX_PHASES : 100000000);
    config.pin = !strcmp(argv[5], "pin");
    check(config.pin || !strcmp(argv[5], "free"), "placement");
    config.page = sysconf(_SC_PAGESIZE);
    check(config.page >= 4096 && config.page <= 65536, "page size");
    if (argc == 7) {
        check(config.workload == COLD, "resident memory requires cold workload");
        config.resident_bytes = (size_t)number(argv[6], 0, MAX_MEMORY_MIB) * 1024 * 1024;
    }
    size_t fault_bytes = 0;
    if (config.workload == PACKED || config.workload == SPREAD) {
        check(config.steps <= MAX_MEMORY_MIB * 1024 * 1024 / (UNITS * config.page), "fault memory limit");
        size_t unit_bytes = config.steps * config.page;
        fault_bytes = UNITS * unit_bytes;
        config.stride = config.workload == PACKED ? unit_bytes : 8 * 1024 * 1024;
        config.span = (UNITS - 1) * config.stride + unit_bytes;
    } else if (config.workload == REVOKE) {
        check(config.steps <= 10000, "revocation event limit");
        struct sigaction action = { .sa_sigaction = fault_handler, .sa_flags = SA_SIGINFO };
        check(!sigemptyset(&action.sa_mask) && !sigaction(SIGSEGV, &action, NULL), "fault handler");
        latencies = calloc(config.steps, sizeof(*latencies));
        check(latencies != NULL, "latency records");
        region = allocate(config.page);
        *region = 37;
    }
    cpu_set_t allowed;
    check(!sched_getaffinity(0, sizeof(allowed), &allowed), "get allowed CPU mask");
    unsigned count = 0;
    for (int cpu = 0; cpu < CPU_SETSIZE && count < config.width; ++cpu)
        if (CPU_ISSET(cpu, &allowed))
            config.cpus[count++] = cpu;
    check(count == config.width, "not enough allowed CPUs");
    setvbuf(stdout, NULL, _IOLBF, 0);
    alarm(165);
    uint64_t digest = 0;
    if (config.workload == COMPUTE || config.workload == COLD) {
        for (unsigned unit = 0; unit < UNITS; ++unit) {
            reference[unit] = compute(unit + 1, config.steps);
            digest ^= reference[unit];
        }
    } else if (config.workload == BARRIER) {
        for (unsigned unit = 0; unit < UNITS; ++unit) {
            for (unsigned phase = 0; phase < config.steps; ++phase)
                reference[unit] += short_task(phase, unit);
            digest += reference[unit];
        }
    }
    printf("steady_config workload=%s online=%ld allowed=%d width=%u rounds=%u steps=%u units=%u "
           "page=%zu pin=%d fault_bytes=%zu span_bytes=%zu resident_bytes=%zu digest=%016" PRIx64 "\n",
           names[kind], sysconf(_SC_NPROCESSORS_ONLN), CPU_COUNT(&allowed), config.width, config.rounds,
           config.steps, UNITS, config.page, config.pin, fault_bytes, config.span, config.resident_bytes, digest);
    if (config.workload == COLD) {
        for (unsigned round = 0; round <= config.rounds; ++round)
            cold_trial(round);
    } else {
        steady_trials();
    }
    if (config.workload == REVOKE) {
        check(!munmap((void *)region, config.page), "unmap protected page");
        free(latencies);
    }
    puts("steady PASS");
    return 0;
}
