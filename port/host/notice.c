#include "notice.h"
#include "ui.h"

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

int notice_showing(void) {
    int n = 0;
    LOCK();
    const uint64_t now = now_ms();
    for (int i = 0; i < NOTICES; i++) n += g_note[i].until > now;
    UNLOCK();
    return n;
}

/* Oldest first, each in a strip of its own, on as many lines as it needs, from the line `top` down. */
void notice_draw(menu_image *im, int top) {
    char text[NOTICES][260];
    uint32_t rgb[NOTICES];
    uint64_t until[NOTICES];
    LOCK();
    for (int i = 0; i < NOTICES; i++) { memcpy(text[i], g_note[i].text, sizeof text[i]); until[i] = g_note[i].until; rgb[i] = g_note[i].rgb; }
    UNLOCK();
    const uint64_t now = now_ms();
    const ui u = ui_on(im);
    const float size = 8.4f, most = 400.0f;
    float y = (float)top;
    for (int pass = 0; pass < NOTICES; pass++) {
        int k = -1, lines;
        for (int i = 0; i < NOTICES; i++)
            if (until[i] > now && (k < 0 || until[i] < until[k])) k = i;
        if (k < 0) break;
        until[k] = 0;
        float w = 0.0f;
        char line[260];
        const char *next = text[k];
        for (lines = 0; *next; lines++) {
            const char *s = next;
            snprintf(line, sizeof line, "%.*s", ui_wrap(UI_REGULAR, size, most, s, &next), s);
            const float lw = ui_width(UI_REGULAR, size, line);
            if (lw > w) w = lw;
        }
        const float h = 11.0f * (float)lines + 5.0f, x = (480.0f - w) / 2.0f;
        if (y + h > 268.0f) break;
        ui_box(&u, x - 11.0f, y, w + 22.0f, h, 0, 4, 0, 4, 0xFF123158u, 0xFF081A36u, UI_EDGE, 0.6f);
        ui_box(&u, x - 10.4f, y + 0.6f, 2.0f, h - 1.2f - 4.0f, 0, 0, 0, 0, 0xFF000000u | rgb[k], 0xFF000000u | rgb[k], 0, 0);
        next = text[k];
        for (int l = 0; *next; l++) {
            const char *s = next;
            snprintf(line, sizeof line, "%.*s", ui_wrap(UI_REGULAR, size, most, s, &next), s);
            ui_text(&u, UI_REGULAR, size, x, y + 5.0f + 11.0f * (float)l, line, 0xFF000000u | rgb[k]);
        }
        y += h + 3.0f;
    }
}
