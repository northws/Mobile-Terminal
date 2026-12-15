/* Build with aarch64-linux-gnu-gcc -O2 -static and run in a UML console.
 * Use different processes: the UML userspace stub serializes one address space.
 * Validate affinity and the result on every allowed CPU. Report overlap separately. */
#define _GNU_SOURCE
#include <inttypes.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t ns(clockid_t id) {
    struct timespec t;
    if (clock_gettime(id, &t)) { perror("clock_gettime"); exit(1); }
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

struct result {
    uint64_t elapsed, hash;
    int cpu;
};

static void worker(int cpu, int gate[2], int report[2]) {
    close(gate[1]);
    close(report[0]);
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(cpu, &one);
    char ready = sched_setaffinity(0, sizeof(one), &one) == 0;
    if (write(report[1], &ready, 1) != 1 || !ready) _exit(2);
    if (read(gate[0], &ready, 1) != 0) _exit(3);
    struct result r = {.cpu = sched_getcpu(), .hash = 1};
    if (r.cpu != cpu) _exit(4);
    uint64_t start = ns(CLOCK_PROCESS_CPUTIME_ID);
    for (unsigned i = 0; i < 200000000; ++i) {
        r.hash ^= r.hash << 13;
        r.hash ^= r.hash >> 7;
        r.hash ^= r.hash << 17;
    }
    r.elapsed = ns(CLOCK_PROCESS_CPUTIME_ID) - start;
    if (sched_getcpu() != cpu || write(report[1], &r, sizeof(r)) != sizeof(r)) _exit(5);
    _exit(0);
}

int main(int argc, char **argv) {
    alarm(60);
    int expected = argc == 2 ? atoi(argv[1]) : 0;
    if (expected < 1 || expected > 64) {
        fprintf(stderr, "Usage: uml-smp-test EXPECTED_CPUS\n");
        return 2;
    }
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof(allowed), &allowed)) return 1;
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    printf("online=%ld allowed=%d expected=%d\n", online, CPU_COUNT(&allowed), expected);
    fflush(stdout);
    if (online != expected || CPU_COUNT(&allowed) != expected) return 1;
    int gate[2], report[2];
    if (pipe(gate) || pipe(report)) return 1;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (!CPU_ISSET(cpu, &allowed)) continue;
        pid_t pid = fork();
        if (pid < 0) return 1;
        if (!pid) worker(cpu, gate, report);
    }
    close(report[1]);
    close(gate[0]);
    char ready;
    for (int i = 0; i < expected; ++i) {
        if (read(report[0], &ready, 1) != 1 || !ready) return 1;
    }
    uint64_t start = ns(CLOCK_MONOTONIC), total = 0;
    close(gate[1]);
    for (int i = 0; i < expected; ++i) {
        struct result r;
        if (read(report[0], &r, sizeof(r)) != sizeof(r) || !CPU_ISSET(r.cpu, &allowed) ||
            r.hash != UINT64_C(0xc616533df992de1e)) return 1;
        CPU_CLR(r.cpu, &allowed);
        total += r.elapsed;
    }
    uint64_t wall = ns(CLOCK_MONOTONIC) - start;
    for (int i = 0; i < expected; ++i) {
        int status;
        if (wait(&status) < 0 || !WIFEXITED(status) || WEXITSTATUS(status)) return 1;
    }
    printf("verified=%d cpu_ms=%" PRIu64 " wall_ms=%" PRIu64 " overlap=%.2f\n",
           expected, total / 1000000, wall / 1000000, (double)total / wall);
    return 0;
}
