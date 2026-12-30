/* The achievements' pictures (badges.h). MIT License (see LICENSE at the repository root). */
#include "badges.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb/stb_image.h"
#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
static SRWLOCK g_lock = SRWLOCK_INIT;
#  define LOCK()   AcquireSRWLockExclusive(&g_lock)
#  define UNLOCK() ReleaseSRWLockExclusive(&g_lock)
#  define make_dir(p) (void)_mkdir(p)
static uint64_t now_ms(void) { return GetTickCount64(); }
#else
#  include <pthread.h>
#  include <sys/stat.h>
#  include <time.h>
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#  define LOCK()   pthread_mutex_lock(&g_lock)
#  define UNLOCK() pthread_mutex_unlock(&g_lock)
#  define make_dir(p) (void)!mkdir(p, 0755)
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
#endif

#define AT_ONCE   4                  /* requests under way */
#define RETRY_MS  60000u             /* after no connection or a server error */
#define MAX_BYTES (512u * 1024u)
#define MAX_SIDE  1024
#define NAME_CAP  80

enum { NEW, WAITING, ASKED, HERE, NEVER };
typedef struct { char *url; char name[NAME_CAP]; int state; uint32_t *px; } badge;

typedef struct answer { struct answer *next; unsigned gen; int k, status; size_t n; uint8_t body[1]; } answer;
typedef struct { unsigned gen; int k; } ticket;

static struct {
    int           on;
    char          dir[2100], ua[320];
    rl_ra_http_fn fetch;
    void         *ud;
    badge        *b;
    int           n, cap, asked, here;
    uint64_t      wait_until;
} B;
static answer  *g_first, *g_last;    /* arrived, for the game thread */
static unsigned g_gen = 1;           /* another one after badge_shutdown: older answers are dropped */

/* The last part of the address, letters and digits only as they come: "12345_lock.png". Only from the web, and
 * only a PNG. */
int badge_file(const char *url, char *out, int cap) {
    if (!url || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))) return 0;
    const char *s = strrchr(url, '/') + 1;
    const int n = (int)strlen(s);
    if (n < 5 || n >= cap || strcmp(s + n - 4, ".png")) return 0;
    for (int i = 0; i < n - 4; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || s[i] == '_' || s[i] == '-')) return 0;
    memcpy(out, s, (size_t)n + 1);
    return 1;
}

/* A PNG as BADGE_SIZE x BADGE_SIZE: each pixel the mean of what it covers (or the nearest one of a small picture). */
static uint32_t *decode(const uint8_t *data, size_t n) {
    int w, h, c;
    if (n > MAX_BYTES || !stbi_info_from_memory(data, (int)n, &w, &h, &c) || w <= 0 || h <= 0 || w > MAX_SIDE || h > MAX_SIDE) return NULL;
    uint8_t *rgba = stbi_load_from_memory(data, (int)n, &w, &h, &c, 4);
    if (!rgba) return NULL;
    uint32_t *px = (uint32_t *)malloc(BADGE_SIZE * BADGE_SIZE * sizeof *px);
    for (int y = 0; px && y < BADGE_SIZE; y++)
        for (int x = 0; x < BADGE_SIZE; x++) {
            const int x0 = x * w / BADGE_SIZE, y0 = y * h / BADGE_SIZE;
            int x1 = (x + 1) * w / BADGE_SIZE, y1 = (y + 1) * h / BADGE_SIZE;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            unsigned s[4] = { 0, 0, 0, 0 }, k = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++, k++) {
                    const uint8_t *p = rgba + ((size_t)j * (size_t)w + (size_t)i) * 4;
                    for (int q = 0; q < 3; q++) s[q] += (unsigned)p[q] * p[3] / 255u;
                    s[3] += p[3];
                }
            const unsigned a = s[3] / k;
            for (int q = 0; q < 3; q++) { s[q] = a ? s[q] * 255u / (a * k) : 0; if (s[q] > 255u) s[q] = 255u; }
            px[y * BADGE_SIZE + x] = a << 24 | s[0] << 16 | s[1] << 8 | s[2];
        }
    stbi_image_free(rgba);
    return px;
}

static void path_of(const badge *b, char *out, size_t cap) { snprintf(out, cap, "%s/ra_badges/%s", B.dir, b->name); }

static void take(badge *b, uint32_t *px) { b->px = px; b->state = HERE; B.here++; }

static int from_file(badge *b) {
    char p[2300];
    path_of(b, p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    uint8_t *data = (uint8_t *)malloc(MAX_BYTES + 1);
    const size_t n = data ? fread(data, 1, MAX_BYTES + 1, f) : 0;
    fclose(f);
    uint32_t *px = data ? decode(data, n) : NULL;
    free(data);
    if (!px) { remove(p); return 0; }     /* half a file: fetched again */
    take(b, px);
    return 1;
}

static void to_file(const badge *b, const uint8_t *data, size_t n) {
    char p[2300];
    snprintf(p, sizeof p, "%s/ra_badges", B.dir);
    make_dir(p);
    path_of(b, p, sizeof p);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    const int ok = fwrite(data, 1, n, f) == n;
    if (fclose(f) != 0 || !ok) remove(p);
}

/* Any thread. */
static void arrived(void *token, int status, const char *body, size_t n) {
    ticket *t = (ticket *)token;
    if (n > MAX_BYTES || !body) n = 0;
    answer *a = (answer *)malloc(sizeof *a + n);
    if (a) {
        a->next = NULL; a->gen = t->gen; a->k = t->k; a->status = status; a->n = n;
        if (n) memcpy(a->body, body, n);
        LOCK();
        if (g_last) g_last->next = a; else g_first = a;
        g_last = a;
        UNLOCK();
    }
    free(t);
}

void badge_init(const char *dir, rl_ra_http_fn fetch, void *ud, const char *user_agent) {
    snprintf(B.dir, sizeof B.dir, "%s", dir);
    snprintf(B.ua, sizeof B.ua, "%s", user_agent);
    B.fetch = fetch;
    B.ud = ud;
    B.on = fetch != NULL;
}

const uint32_t *badge_get(const char *url) {
    if (!B.on || !url || !url[0]) return NULL;
    for (int i = 0; i < B.n; i++)
        if (!strcmp(B.b[i].url, url)) {
            if (B.b[i].state == NEW) B.b[i].state = WAITING;
            return B.b[i].px;
        }
    if (B.n == B.cap) {
        const int cap = B.cap ? B.cap * 2 : 64;
        badge *p = (badge *)realloc(B.b, sizeof *p * (size_t)cap);
        if (!p) return NULL;
        B.b = p;
        B.cap = cap;
    }
    badge *b = &B.b[B.n];
    memset(b, 0, sizeof *b);
    b->url = (char *)malloc(strlen(url) + 1);
    if (!b->url) return NULL;
    strcpy(b->url, url);
    B.n++;
    if (!badge_file(url, b->name, sizeof b->name)) b->state = NEVER;
    else if (!from_file(b)) b->state = WAITING;
    return b->px;
}

int badge_step(void) {
    if (!B.on) return 0;
    LOCK();
    answer *a = g_first;                  /* one a frame: reading a picture takes a moment */
    if (a && !(g_first = a->next)) g_last = NULL;
    UNLOCK();
    if (a && a->gen == g_gen && a->k < B.n) {
        badge *b = &B.b[a->k];
        uint32_t *px = a->status == 200 ? decode(a->body, a->n) : NULL;
        B.asked--;
        if (px) { take(b, px); to_file(b, a->body, a->n); }
        else if (a->status > 0 && a->status < 500 && a->status != 429) b->state = NEVER;   /* no such picture, or not one */
        else { b->state = NEW; B.wait_until = now_ms() + RETRY_MS; }   /* asked for again when it is to be shown then */
    }
    free(a);
    if (B.asked < AT_ONCE && now_ms() >= B.wait_until)
        for (int i = 0; i < B.n && B.asked < AT_ONCE; i++) {
            if (B.b[i].state != WAITING) continue;
            ticket *t = (ticket *)malloc(sizeof *t);
            if (!t) break;
            t->gen = g_gen; t->k = i;
            B.b[i].state = ASKED;
            B.asked++;
            B.fetch(B.b[i].url, NULL, NULL, B.ua, arrived, t, B.ud);
        }
    return B.here;
}

void badge_shutdown(void) {
    for (int i = 0; i < B.n; i++) { free(B.b[i].url); free(B.b[i].px); }
    free(B.b);
    memset(&B, 0, sizeof B);
    LOCK();
    g_gen++;
    while (g_first) { answer *a = g_first; g_first = a->next; free(a); }
    g_last = NULL;
    UNLOCK();
}
