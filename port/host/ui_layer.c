/* The port's own windows as a picture of their own (ui_layer.h). MIT License (see LICENSE at the repository root). */
#include "ui_layer.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
static SRWLOCK g_lock = SRWLOCK_INIT;
#  define LOCK()   AcquireSRWLockExclusive(&g_lock)
#  define UNLOCK() ReleaseSRWLockExclusive(&g_lock)
#else
#  include <pthread.h>
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#  define LOCK()   pthread_mutex_lock(&g_lock)
#  define UNLOCK() pthread_mutex_unlock(&g_lock)
#endif

typedef struct { uint32_t *px; int w, h; size_t cap; } picture;
static picture g_shown, g_drawn;       /* g_drawn is only the drawing thread's */
static int g_on;
static unsigned g_serial;

uint32_t *ui_layer_begin(int w, int h) {
    const size_t n = (size_t)w * (size_t)h;
    if (w <= 0 || h <= 0) return NULL;
    if (n > g_drawn.cap) {
        uint32_t *p = (uint32_t *)realloc(g_drawn.px, n * sizeof *p);
        if (!p) return NULL;
        g_drawn.px = p;
        g_drawn.cap = n;
    }
    g_drawn.w = w; g_drawn.h = h;
    memset(g_drawn.px, 0, n * sizeof *g_drawn.px);
    return g_drawn.px;
}

void ui_layer_end(void) {
    LOCK();
    const picture p = g_shown;
    g_shown = g_drawn;
    g_drawn = p;
    g_on = 1;
    g_serial++;
    UNLOCK();
}

void ui_layer_hide(void) {
    LOCK();
    if (g_on) g_serial++;
    g_on = 0;
    UNLOCK();
}

unsigned ui_layer_serial(void) {
    LOCK();
    const unsigned s = g_serial;
    UNLOCK();
    return s;
}

const uint32_t *ui_layer_lock(int *w, int *h, unsigned *serial) {
    LOCK();
    if (!g_on) { UNLOCK(); return NULL; }
    *w = g_shown.w; *h = g_shown.h;
    *serial = g_serial;
    return g_shown.px;
}
void ui_layer_unlock(void) { UNLOCK(); }
