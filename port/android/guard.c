/* guard <program> [arguments]: runs a program that Android's filter for apps would stop, and answers the system calls the
 * filter refuses. Android ends a program that makes a call it does not know (SIGSYS); ours are static Linux programs
 * (Zig's compiler), and on x86-64 their C library still makes the old calls open, stat ... Those become today's openat,
 * newfstatat ...; anything else is answered with "no such call", as an old kernel does. BuildService.java uses this only
 * where the program was ended that way. MIT License (see LICENSE at the repository root). */
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__aarch64__)
typedef struct user_pt_regs regs_t;
static int answer(regs_t *r) { r->regs[0] = (unsigned long long)-ENOSYS; return 1; }
#elif defined(__x86_64__)
typedef struct user_regs_struct regs_t;
static int answer(regs_t *r) {
    const unsigned long long at = (unsigned long long)AT_FDCWD, a = r->rdi, b = r->rsi, c = r->rdx;
    long n;
    unsigned long long d = 0;
    switch (r->orig_rax) {
    case SYS_open:     n = SYS_openat;     d = c; break;
    case SYS_stat:     n = SYS_newfstatat; break;
    case SYS_lstat:    n = SYS_newfstatat; d = AT_SYMLINK_NOFOLLOW; break;
    case SYS_access:   n = SYS_faccessat;  break;
    case SYS_readlink: n = SYS_readlinkat; d = c; break;
    case SYS_unlink:   n = SYS_unlinkat;   r->rdi = at; r->rsi = a; r->rdx = 0; goto again;
    case SYS_mkdir:    n = SYS_mkdirat;    break;
    case SYS_rename:   n = SYS_renameat;   r->rdi = at; r->rsi = a; r->rdx = at; r->r10 = b; goto again;
    default:           r->rax = (unsigned long long)-ENOSYS; return 1;
    }
    r->rdi = at; r->rsi = a; r->rdx = b; r->r10 = d;
again:
    r->rax = (unsigned long long)n;
    r->rip -= 2;                                        /* the syscall instruction once more */
    return 1;
}
#endif

static int blocked(pid_t t) {
    siginfo_t i;
    regs_t r;
    struct iovec v = { &r, sizeof r };
    if (ptrace(PTRACE_GETSIGINFO, t, 0, &i) != 0 || i.si_code != 1 /* SYS_SECCOMP */) return 0;
    if (ptrace(PTRACE_GETREGSET, t, (void *)NT_PRSTATUS, &v) != 0 || !answer(&r)) return 0;
    return ptrace(PTRACE_SETREGSET, t, (void *)NT_PRSTATUS, &v) == 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: guard <program> [arguments]\n"); return 2; }
    const pid_t kid = fork();
    if (kid == 0) {
        if (ptrace(PTRACE_TRACEME, 0, 0, 0) != 0) { perror("guard: ptrace"); _exit(126); }
        execv(argv[1], argv + 1);
        perror("guard: exec");
        _exit(127);
    }
    if (kid < 0) { perror("guard: fork"); return 126; }
    int s, first = 1;
    for (;;) {
        const pid_t t = waitpid(-1, &s, __WALL);
        if (t < 0) { if (errno == EINTR) continue; return 126; }
        if (WIFEXITED(s) || WIFSIGNALED(s)) {
            if (t != kid) continue;
            return WIFEXITED(s) ? WEXITSTATUS(s) : 128 + WTERMSIG(s);
        }
        if (!WIFSTOPPED(s)) continue;
        int sig = WSTOPSIG(s);
        if (first && t == kid) {                            /* the program is loaded: its threads too, and none outlives us */
            first = 0;
            ptrace(PTRACE_SETOPTIONS, t, 0, PTRACE_O_TRACECLONE | PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK | PTRACE_O_EXITKILL);
            sig = 0;
        } else if (s >> 16 || sig == SIGSTOP) sig = 0;      /* a new thread */
        else if (sig == SIGSYS && blocked(t)) sig = 0;
        ptrace(PTRACE_CONT, t, 0, (void *)(long)sig);
    }
}
