#include "notice.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
static SRWLOCK g_lock = SRWLOCK_INIT;
#  define LOCK()   AcquireSRWLockExclusive(&g_lock)
#  define UNLOCK() ReleaseSRWLockExclusive(&g_lock)
static uint64_t now_ms(void) { return GetTickCount64(); }
#else
#  include <pthread.h>
#  include <time.h>
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#  define LOCK()   pthread_mutex_lock(&g_lock)
#  define UNLOCK() pthread_mutex_unlock(&g_lock)
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
#endif

#define NOTICES 4
static struct { char text[260]; uint64_t until; uint32_t rgb; } g_note[NOTICES];

void notice_post(const char *text, unsigned ms) { notice_post_rgb(text, ms, 0xFFD040u); }

void notice_post_rgb(const char *text_in, unsigned ms, uint32_t rgb) {
    if (!text_in || !text_in[0]) return;
    char text[sizeof g_note[0].text];
    size_t n = 0;
    for (; text_in[n] && n + 1 < sizeof text; n++) {
        const unsigned char c = (unsigned char)text_in[n];
        text[n] = c == '\t' || c == '\n' || c == '\r' ? ' ' : c < 0x20 || c > 0x7E ? '?' : (char)c;
    }
    text[n] = '\0';
    const uint64_t until = now_ms() + (ms ? ms : 8000u);
    LOCK();
    int k = -1;
    for (int i = 0; i < NOTICES && k < 0; i++) if (!strcmp(g_note[i].text, text)) k = i;
    if (k < 0) {
        k = 0;
        for (int i = 1; i < NOTICES; i++) if (g_note[i].until < g_note[k].until) k = i;
        snprintf(g_note[k].text, sizeof g_note[k].text, "%s", text);
    }
    if (until > g_note[k].until) g_note[k].until = until;
    g_note[k].rgb = rgb & 0xFFFFFFu;
    UNLOCK();
}

static void shade(menu_image *im, int x, int y, int w, int h) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < im->h; j++)
        for (int i = x < 0 ? 0 : x; i < x + w && i < im->w; i++) {
            uint32_t *p = &im->px[j * im->w + i];
            const uint32_t d = *p;
            *p = 0xFF000000u | ((d >> 2) & 0x3F3F3Fu);
        }
}

/* Oldest first, each wrapped at the screen's width (6-pixel cells), under the plugins' toasts. */
void notice_draw(menu_image *im) {
    char text[NOTICES][260];
    uint32_t rgb[NOTICES];
    uint64_t until[NOTICES];
    LOCK();
    for (int i = 0; i < NOTICES; i++) { memcpy(text[i], g_note[i].text, sizeof text[i]); until[i] = g_note[i].until; rgb[i] = g_note[i].rgb; }
    UNLOCK();
    const uint64_t now = now_ms();
    const int cols = (im->w - 16) / 6;
    int y = 40;
    for (int pass = 0; pass < NOTICES; pass++) {
        int k = -1;
        for (int i = 0; i < NOTICES; i++)
            if (until[i] > now && (k < 0 || until[i] < until[k])) k = i;
        if (k < 0) break;
        const char *s = text[k];
        until[k] = 0;
        while (*s && y < im->h - 12) {
            int n = (int)strlen(s);
            if (n > cols) {
                n = cols;
                while (n > cols / 2 && s[n] != ' ') n--;
            }
            char line[260];
            snprintf(line, sizeof line, "%.*s", n, s);
            const int w = menu_text_width(line) + 8, x = (im->w - w) / 2;
            shade(im, x, y - 3, w, 13);
            menu_text(im, x + 4, y, line, rgb[k]);
            y += 13;
            s += n;
            while (*s == ' ') s++;
        }
        y += 3;
    }
}
