/* adhoc_link_posix.h: the few Windows calls adhoc_link.c makes, on POSIX sockets and threads, so
 * Multi Mode direct play (docs/multimode-direct.md) runs the same code and protocol on Linux.
 * Included only when not on Windows; adhoc_link.c's Windows build does not see it.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ADHOC_LINK_POSIX_H
#define PSP2I_ADHOC_LINK_POSIX_H
/* Needs _GNU_SOURCE before the first system header (pthread_timedjoin_np): its includers define it. */

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

typedef int       SOCKET;
typedef int32_t   LONG;
typedef uint32_t  DWORD;
typedef int       BOOL;
typedef uint64_t  ULONGLONG;
typedef void     *LPVOID;
typedef intptr_t  INT_PTR;
typedef void     *HANDLE;
typedef pthread_mutex_t CRITICAL_SECTION;
#define u_long  unsigned long
#define u_short unsigned short
#define TRUE 1
#define WINAPI
#define INVALID_SOCKET (-1)
#define closesocket close
#define WSAEWOULDBLOCK EINPROGRESS
static int WSAGetLastError(void) { return errno; }

/* a broken connection is an error from send(), never SIGPIPE (which would end the game); only in
 * adhoc_link.c itself (the link's own ->send member keeps its name elsewhere) */
#ifdef PSP2I_ADHOC_LINK_IMPL
#define send(s, b, n, f) send((s), (b), (size_t)(n), (f) | MSG_NOSIGNAL)
#endif
#define getsockopt(s, l, o, v, n) getsockopt((s), (l), (o), (v), (socklen_t *)(n))

static void posix_nonblock(SOCKET s, unsigned long on) {
    const int f = fcntl(s, F_GETFL, 0);
    if (f >= 0) fcntl(s, F_SETFL, on ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK));
}
#define ioctlsocket(s, cmd, p) posix_nonblock((s), *(p))

/* Windows' select() ignores its first argument; POSIX needs the highest descriptor + 1 */
static int posix_nfds(const fd_set *a, const fd_set *b, const fd_set *c) {
    for (int fd = FD_SETSIZE - 1; fd >= 0; fd--)
        if ((a && FD_ISSET(fd, a)) || (b && FD_ISSET(fd, b)) || (c && FD_ISSET(fd, c))) return fd + 1;
    return 0;
}
static int posix_select(fd_set *r, fd_set *w, fd_set *e, struct timeval *tv) { return select(posix_nfds(r, w, e), r, w, e, tv); }
#define select(n, r, w, e, tv) posix_select((r), (w), (e), (tv))
static int fdset_empty(const fd_set *s) { return posix_nfds(s, NULL, NULL) == 0; }

static void InitializeCriticalSection(CRITICAL_SECTION *m) {   /* Windows' critical sections are recursive */
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
}
#define EnterCriticalSection(m) pthread_mutex_lock(m)
#define LeaveCriticalSection(m) pthread_mutex_unlock(m)
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (LONG)(v), __ATOMIC_SEQ_CST)
#define InterlockedIncrement(p) __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)

static ULONGLONG GetTickCount64(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (ULONGLONG)t.tv_sec * 1000u + (ULONGLONG)t.tv_nsec / 1000000u;
}
static void Sleep(DWORD ms) {
    struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}

/* Threads: a HANDLE is a pthread; the start arguments are the thread's own (it frees them), so
 * CloseHandle right after CreateThread (a detached thread) is safe. */
#ifdef __ANDROID__                                    /* no pthread_timedjoin_np: the thread says itself that it is over */
typedef struct { int over, users; } posix_end;        /* the thread's and its HANDLE's */
static void posix_end_leave(posix_end *e) { if (__atomic_sub_fetch(&e->users, 1, __ATOMIC_ACQ_REL) == 0) free(e); }
#else
typedef char posix_end;
#endif
typedef struct { pthread_t t; int joined; posix_end *end; } posix_thread;
typedef struct { DWORD (*fn)(LPVOID); LPVOID arg; posix_end *end; } posix_start;
static void *posix_tramp(void *p) {
    posix_start s = *(posix_start *)p;
    free(p);
    s.fn(s.arg);
#ifdef __ANDROID__
    __atomic_store_n(&s.end->over, 1, __ATOMIC_RELEASE);
    posix_end_leave(s.end);
#endif
    return NULL;
}
static HANDLE CreateThread(void *sa, size_t stack, DWORD (*fn)(LPVOID), LPVOID arg, DWORD flags, DWORD *id) {
    (void)sa; (void)stack; (void)flags; (void)id;
    posix_thread *h = (posix_thread *)calloc(1, sizeof *h);
    posix_start *s = (posix_start *)malloc(sizeof *s);
    if (!h || !s) { free(h); free(s); return NULL; }
    s->fn = fn;
    s->arg = arg;
#ifdef __ANDROID__
    h->end = s->end = (posix_end *)calloc(1, sizeof *h->end);
    if (!h->end) { free(h); free(s); return NULL; }
    h->end->users = 2;
#endif
    if (pthread_create(&h->t, NULL, posix_tramp, s) != 0) { free(h->end); free(h); free(s); return NULL; }
    return h;
}
static DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    posix_thread *p = (posix_thread *)h;
#ifdef __ANDROID__
    for (const ULONGLONG t0 = GetTickCount64(); ; Sleep(2)) {
        if (__atomic_load_n(&p->end->over, __ATOMIC_ACQUIRE)) { pthread_join(p->t, NULL); p->joined = 1; return 0; }
        if (GetTickCount64() - t0 >= ms) return 0x102;
    }
#else
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (time_t)(ms / 1000);
    until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    if (pthread_timedjoin_np(p->t, NULL, &until) == 0) { p->joined = 1; return 0; }
    return 0x102;   /* WAIT_TIMEOUT */
#endif
}
static void CloseHandle(HANDLE h) {
    posix_thread *p = (posix_thread *)h;
    if (!p->joined) pthread_detach(p->t);
#ifdef __ANDROID__
    posix_end_leave(p->end);
#endif
    free(p);
}

static void posix_random(void *out, size_t n) {   /* the kernel's random bytes */
    FILE *f = fopen("/dev/urandom", "rb");
    size_t got = f ? fread(out, 1, n, f) : 0;
    if (f) fclose(f);
    for (size_t i = got; i < n; i++) ((uint8_t *)out)[i] = (uint8_t)(rand() ^ (int)GetTickCount64());
}

#endif
