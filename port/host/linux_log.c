/* See linux_log.h. MIT License (see LICENSE at the repository root). */
#ifndef _WIN32
#define _GNU_SOURCE
#include "linux_log.h"

#include "crash_memory.h"
#include "logfile.h"
#include "plus1_version.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __ANDROID__                         /* no execinfo.h before Android 13 */
#  include <dlfcn.h>
#  include <unwind.h>
typedef struct { void **at; int n, max; } trace;
static _Unwind_Reason_Code trace_step(struct _Unwind_Context *c, void *p) {
    trace *t = (trace *)p;
    if (t->n == t->max) return _URC_END_OF_STACK;
    t->at[t->n++] = (void *)_Unwind_GetIP(c);
    return _URC_NO_REASON;
}
static int backtrace(void **at, int max) { trace t = { at, 0, max }; _Unwind_Backtrace(trace_step, &t); return t.n; }
static void backtrace_symbols_fd(void *const *at, int n, int fd) {
    for (int i = 0; i < n; i++) {
        Dl_info d;
        memset(&d, 0, sizeof d);
        dladdr(at[i], &d);
        dprintf(fd, "  #%02d %s+0x%zx %s\n", i, d.dli_fname ? d.dli_fname : "?", (size_t)((char *)at[i] - (char *)d.dli_fbase), d.dli_sname ? d.dli_sname : "");
    }
}
#  define SYSTEM "Android"
#else
#  include <execinfo.h>
#  define SYSTEM "Linux"
#endif

static char g_path[700], g_memory[700];

void linux_console_log(const char *dir) {
    char path[700];
    log_path(path, sizeof path, dir, "console_log.txt");
    FILE *f = log_open_rotated(path);
    if (!f) return;
    fflush(NULL);
    dup2(fileno(f), STDOUT_FILENO);
    dup2(fileno(f), STDERR_FILENO);
    fclose(f);
    setvbuf(stdout, NULL, _IOLBF, 0);
    const time_t now = time(NULL);
    fprintf(stderr, "\n==== InfinityPlus1 " PLUS1_VERSION ", %.24s\n", ctime(&now));
}

/* Not everything here is safe in a signal handler; the program is lost anyway, and a second fault ends it. */
static void on_crash(int sig, siginfo_t *si, void *ctx) {
    (void)ctx;
    static volatile sig_atomic_t once;
    if (once++) { signal(sig, SIG_DFL); raise(sig); return; }
    alarm(20);                                /* should the report hang */
    crash_memory_rotate(g_path, 1024 * 1024);
    fprintf(stderr, "\n==== crash: signal %d (%s), report written to %s ====\n", sig, strsignal(sig), g_path);
    FILE *f = freopen(g_path, "a", stderr);
    if (!f) f = stderr;
    const time_t now = time(NULL);
    fprintf(f, "\n==== crash %.24s, InfinityPlus1 " PLUS1_VERSION ", " SYSTEM "\n  signal %d (%s), address %p\n", ctime(&now), sig, strsignal(sig), si->si_addr);
    fflush(f);
    void *at[48];
    const int n = backtrace(at, 48);
    backtrace_symbols_fd(at, n, fileno(f));
    fprintf(f, "  last recompiled function entered: 0x%08X\n", psp_trace_last());
    uint32_t r[32];
    crash_memory_regs(r);
    for (int i = 0; i < 32; i += 4)
        fprintf(f, "  %-4s 0x%08X  %-4s 0x%08X  %-4s 0x%08X  %-4s 0x%08X\n", psp_reg_names[i], r[i], psp_reg_names[i + 1], r[i + 1],
                psp_reg_names[i + 2], r[i + 2], psp_reg_names[i + 3], r[i + 3]);
    fflush(f);
    const char *why;
    if (crash_memory_save(g_memory, &why) == 0) fprintf(f, "  the game's memory: written to %s\n", g_memory);
    else fprintf(f, "  the game's memory: not kept: %s\n", why);
    fflush(f);
    crash_memory_text(f);
    psp_sched_dump(f);
    fflush(f);
    signal(sig, SIG_DFL);
    raise(sig);
}

void linux_crash_log(const char *dir) {
    static uint8_t stack[256 * 1024];         /* its own, for when the program's is used up */
    void *warm[2];
    backtrace(warm, 2);                       /* loads what it needs now, not in the handler */
    log_path(g_path, sizeof g_path, dir, "crash_log.txt");
    log_path(g_memory, sizeof g_memory, dir, "crash_memory.bin");
    stack_t ss;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = stack;
    ss.ss_size = sizeof stack;
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    static const int SIGS[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    for (size_t i = 0; i < sizeof SIGS / sizeof SIGS[0]; i++) sigaction(SIGS[i], &sa, NULL);
}
#else
typedef int linux_log_is_for_linux;
#endif
