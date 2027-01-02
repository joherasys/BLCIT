/* Locks a helper down before it is given anything untrusted. Afterwards it can use the two pipes it has, memory, and threads of its own.
   The kernel refuses everything else: files, the network, other programs and processes, and new code. Included by kid.c and the tests' helpers. */
#ifndef BLCIT_JAIL_H
#define BLCIT_JAIL_H
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <malloc.h>
#include <signal.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifndef __x86_64__
#error "the system call filter is written for 64-bit x86"
#endif
#define JAILED "JAIL"                                        /* sent once the helper is locked down, and never before */
static inline int jail_filter(void) {
#define LD(f) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, f))
#define RET(v) BPF_STMT(BPF_RET | BPF_K, v)
#define YES(n) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_##n, 0, 1), RET(SECCOMP_RET_ALLOW)
#define NO(e) RET(SECCOMP_RET_ERRNO | (e))
    struct sock_filter f[] = {
        LD(arch), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0), RET(SECCOMP_RET_KILL_PROCESS),
        LD(nr), BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1), RET(SECCOMP_RET_KILL_PROCESS),         /* the other way to number system calls */
        YES(read), YES(write), YES(close), YES(munmap), YES(mremap), YES(madvise), YES(brk), YES(futex), YES(exit), YES(exit_group),
        YES(rt_sigreturn), YES(rt_sigprocmask), YES(restart_syscall), YES(set_robust_list), YES(rseq), YES(sched_yield), YES(sched_getaffinity),
        YES(nanosleep), YES(clock_nanosleep), YES(clock_gettime), YES(getrandom), YES(gettid), YES(getpid),
        /* memory, but never memory that can be run as code */
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mmap, 1, 0), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mprotect, 0, 4),
        LD(args[2]), BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1), NO(EACCES), RET(SECCOMP_RET_ALLOW),
        /* threads, but never processes. clone3 hides its flags from a filter, so the C library is told to use clone */
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone3, 0, 1), NO(ENOSYS),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 3), LD(args[0]), BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x10000 /* CLONE_THREAD */, 0, 1), RET(SECCOMP_RET_ALLOW),
        NO(EPERM) };
    struct sock_fprog p = { sizeof f / sizeof *f, f };
    return !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &p);
#undef LD
#undef RET
#undef YES
#undef NO
}
/* Every step must work, or the helper ends before it has read anything. */
static inline void jail(void) {
    struct rlimit no = { 0, 0 }, mem = { 1536u << 20, 1536u << 20 }; mallopt(M_ARENA_MAX, 2);
    if (setrlimit(RLIMIT_CORE, &no) || setrlimit(RLIMIT_FSIZE, &no) || setrlimit(RLIMIT_AS, &mem) || prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) || syscall(SYS_close_range, 3u, ~0u, 0u) || !jail_filter() || write(1, JAILED, 4) != 4) _exit(1);
}
/* First thing of all: the helper never outlives BLCIT. */
static inline void jail_early(void) { prctl(PR_SET_PDEATHSIG, SIGKILL); }
#endif
