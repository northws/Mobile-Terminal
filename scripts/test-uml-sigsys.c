// ARM64 guest regression for the signal ABI used by Chromium's sandbox.
#define _GNU_SOURCE
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

static volatile sig_atomic_t matched;

static void check_pc(int signo, siginfo_t *info, void *context) {
    const ucontext_t *uc = context;
    matched = signo == SIGSYS && info->si_syscall == SYS_getppid &&
        (uintptr_t)info->si_call_addr == uc->uc_mcontext.pc;
}

int main(void) {
    struct sigaction action = { .sa_sigaction = check_pc, .sa_flags = SA_SIGINFO };
    sigemptyset(&action.sa_mask);
    struct sock_filter rules[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog filter = { .len = sizeof(rules) / sizeof(rules[0]), .filter = rules };
    if (sigaction(SIGSYS, &action, NULL) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
        prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter)) {
        perror("SIGSYS test setup");
        return 2;
    }
    syscall(SYS_getppid);
    puts(matched ? "SIGSYS user PC matches" : "SIGSYS user PC mismatch");
    return matched ? 0 : 1;
}
