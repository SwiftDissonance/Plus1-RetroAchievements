/* See touch.h. MIT License (see LICENSE at the repository root). */
#include "touch.h"

#include "icons.h"
#include "menu.h"
#include "pad_bind.h"
#include "ui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Places in ui.h's units: the window is 480 wide, and H high (216 on a 20:9 screen, 360 on a 4:3 one). */
enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_TRI, B_CIR, B_CRO, B_SQU, B_L, B_R, B_SELECT, B_START, B_MENU, B_N };
typedef struct { uint32_t bit; int in; float x, y, rx, ry; } button;   /* in: its picture (PADI_*), 0: it is written */
static button g_b[B_N];
static float g_sx, g_sy, g_sr, g_h = 270.0f, g_k = 1.0f;   /* the stick; the window's height; its pixels per unit */
static int g_w_px, g_h_px;

static void put(int i, uint32_t bit, int in, float x, float y, float rx, float ry) { g_b[i] = (button){ bit, in, x, y, rx, ry }; }

void touch_size(int w, int h) {
    if (w <= 0 || h <= 0 || (w == g_w_px && h == g_h_px)) return;
    g_w_px = w; g_h_px = h;
    g_k = (float)w / 480.0f;
    g_h = (float)h / g_k;
    const float H = g_h, lx = 62.0f, rx = 480.0f - 64.0f, fy = H - 62.0f, o = 25.0f, r = 14.5f, dy = H > 250.0f ? H - 156.0f : H - 139.0f, d = 17.0f, e = 10.5f;
    g_sx = lx; g_sy = H - 54.0f; g_sr = 35.0f;
    put(B_UP, 0x0010, PADI_UP, lx, dy - d, e, e);        put(B_DOWN, 0x0040, PADI_DOWN, lx, dy + d, e, e);
    put(B_LEFT, 0x0080, PADI_LEFT, lx - d, dy, e, e);    put(B_RIGHT, 0x0020, PADI_RIGHT, lx + d, dy, e, e);
    put(B_TRI, 0x1000, PADI_TRIANGLE, rx, fy - o, r, r); put(B_CIR, 0x2000, PADI_CIRCLE, rx + o, fy, r, r);
    put(B_CRO, 0x4000, PADI_CROSS, rx, fy + o, r, r);    put(B_SQU, 0x8000, PADI_SQUARE, rx - o, fy, r, r);
    put(B_L, 0x0100, 0, 46, 19, 30, 10);                 put(B_R, 0x0200, 0, 480 - 46, 19, 30, 10);
    put(B_SELECT, 0x0001, 0, 240 - 26, H - 12, 22, 7);   put(B_START, 0x0008, 0, 240 + 26, H - 12, 22, 7);
    put(B_MENU, 0, 0, 240, 11, 20, 7);
}

/* ---- the fingers ---- */
enum { F_BUTTONS, F_STICK, F_CAMERA, F_MENU };
static struct { int64_t id; int on, what; float x, y; } g_f[10];
static float g_dx, g_dy, g_kx, g_ky;
static int g_menu;
static uint32_t g_held;                 /* B_* */

static int on(const button *b, float x, float y) {        /* a little more than what is drawn */
    return fabsf(x - b->x) <= b->rx * 1.2f + 1.0f && fabsf(y - b->y) <= b->ry * 1.2f + 1.0f;
}

void touch_finger(int what, int64_t id, float x, float y) {
    const int n = (int)(sizeof g_f / sizeof g_f[0]);
    int i = 0;
    x /= g_k; y /= g_k;
    while (i < n && !(g_f[i].on && g_f[i].id == id)) i++;
    if (what == TOUCH_DOWN) {
        if (i == n) for (i = 0; i < n && g_f[i].on; i++) { }
        if (i == n) return;
        int hit = on(&g_b[B_MENU], x, y) ? F_MENU : -1;
        for (int k = 0; k < B_MENU && hit < 0; k++) if (on(&g_b[k], x, y)) hit = F_BUTTONS;
        const float dx = x - g_sx, dy = y - g_sy;
        if (hit < 0 && dx * dx + dy * dy <= g_sr * g_sr * 2.2f) hit = F_STICK;
        if (hit < 0) hit = x > 240.0f ? F_CAMERA : F_BUTTONS;
        g_f[i].on = 1; g_f[i].id = id; g_f[i].what = hit;
        if (hit == F_MENU) g_menu = 1;
    } else if (i == n) return;
    else if (g_f[i].what == F_CAMERA) { g_dx += (x - g_f[i].x) * g_k; g_dy += (y - g_f[i].y) * g_k; }
    g_f[i].x = x; g_f[i].y = y;
    if (what == TOUCH_UP) g_f[i].on = 0;
}

void touch_let_go(void) { memset(g_f, 0, sizeof g_f); g_dx = g_dy = 0.0f; g_menu = 0; }

int touch_read(uint32_t *buttons, uint8_t *ax, uint8_t *ay, float *dx, float *dy, int *menu) {
    int used = g_menu;
    g_held = 0; g_kx = g_ky = 0.0f;
    *buttons = 0;
    for (size_t i = 0; i < sizeof g_f / sizeof g_f[0]; i++) {
        if (!g_f[i].on) continue;
        used = 1;
        if (g_f[i].what == F_STICK) {
            g_kx = (g_f[i].x - g_sx) / g_sr; g_ky = (g_f[i].y - g_sy) / g_sr;
            const float m = sqrtf(g_kx * g_kx + g_ky * g_ky);
            if (m > 1.0f) { g_kx /= m; g_ky /= m; }
        } else if (g_f[i].what == F_BUTTONS)
            for (int k = 0; k < B_MENU; k++) if (on(&g_b[k], g_f[i].x, g_f[i].y)) { g_held |= 1u << k; *buttons |= g_b[k].bit; }
    }
    *ax = (uint8_t)(128.0f + g_kx * 127.0f); *ay = (uint8_t)(128.0f + g_ky * 127.0f);
    *dx = g_dx; *dy = g_dy; *menu = g_menu;
    g_dx = g_dy = 0.0f; g_menu = 0;
    return used;
}

/* ---- the picture ---- */
static uint32_t with(uint32_t c, float a) { return (uint32_t)((a > 1.0f ? 1.0f : a) * 255.0f) << 24 | (c & 0xFFFFFFu); }

const uint32_t *touch_picture(int color, int alpha, int *w, int *h, unsigned *serial) {
    static uint32_t *px;
    static int pw, ph, was_color = -1, was_alpha;
    static uint32_t was_held;
    static unsigned n;
    static const uint32_t TINT[TOUCH_COLORS] = { 0, 0xFFFFFFu, 0x000000u, 0xFFD91Au, 0x33E6FFu, 0xFF66BFu };
    if (!g_w_px) return NULL;
    int iw = g_w_px, ih = g_h_px;
    while (iw > 1400) { iw /= 2; ih /= 2; }                /* sharp enough for these, and a quarter of the work */
    if (!px || pw != iw || ph != ih) {
        free(px);
        px = (uint32_t *)malloc((size_t)iw * (size_t)ih * 4);
        if (!px) { pw = 0; return NULL; }
        pw = iw; ph = ih; was_color = -1;
    }
    *w = iw; *h = ih;
    if (color != was_color || alpha != was_alpha || g_held != was_held) {
        menu_image im = { px, iw, ih, 1 };
        const ui o = ui_on(&im), *u = &o;
        const uint32_t tint = color > 0 && color < TOUCH_COLORS ? TINT[color] : 0xE8F2FFu;
        const int plain = color > 0;
        const float base = (float)alpha / 10.0f;
        static const char *const NAME[B_N] = { [B_L] = "L", [B_R] = "R", [B_SELECT] = "SELECT", [B_START] = "START", [B_MENU] = "MENU" };
        memset(px, 0, (size_t)iw * (size_t)ih * 4);
        ui_round(u, g_sx - g_sr, g_sy - g_sr, 2 * g_sr, 2 * g_sr, g_sr, with(0x0B2144u, base * 0.5f), with(0x050F22u, base * 0.5f), with(tint, base), 1.2f);
        for (int i = 0; i < B_N; i++) {
            const button *b = &g_b[i];
            const int down = g_held >> i & 1;
            const float a = down ? base * 1.9f + 0.15f : base;
            const uint32_t in = down ? with(0x58D0FFu, a * 0.6f) : with(0x0B2144u, base * 0.6f);
            const float r = b->in ? b->rx : 4.0f;
            const int dpad = i <= B_RIGHT;
            ui_round(u, b->x - b->rx, b->y - b->ry, 2 * b->rx, 2 * b->ry, dpad ? 4.0f : r, in, in, with(tint, a * (b->in && !dpad ? 0.0f : 0.8f)), 0.8f);
            if (dpad) {
                const float s = 4.2f, dx = i == B_LEFT ? -1.0f : i == B_RIGHT ? 1.0f : 0.0f, dy = i == B_UP ? -1.0f : i == B_DOWN ? 1.0f : 0.0f;
                ui_tri(u, b->x + dx * s, b->y + dy * s, b->x - dx * s * 0.7f + dy * s, b->y - dy * s * 0.7f + dx * s,
                       b->x - dx * s * 0.7f - dy * s, b->y - dy * s * 0.7f - dx * s, with(tint, a * 1.3f));
            } else if (b->in) ui_icon(u, b->x, b->y, 2 * b->rx, icon_of_pad(IC_PS5, b->in), a * 1.5f > 1.0f ? 1.0f : a * 1.5f, plain ? tint | 0xFF000000u : 0);
            else ui_text_mid(u, UI_BOLD, b->ry * 1.05f, b->x, b->y - b->ry * 0.38f, NAME[i], with(tint, a * 1.5f));
        }
        was_color = color; was_alpha = alpha; was_held = g_held;
        n++;
    }
    *serial = n;
    return px;
}

const uint32_t *touch_knob(int *n, float *x, float *y, float *size) {
    enum { N = 96 };
    static uint32_t px[N * N];
    if (!px[N * N / 2 + N / 2])
        for (int i = 0; i < N * N; i++) {
            const float dx = (float)(i % N) - N / 2 + 0.5f, dy = (float)(i / N) - N / 2 + 0.5f, d = N / 2 - 1.0f - sqrtf(dx * dx + dy * dy);
            px[i] = (uint32_t)((d < 0.0f ? 0.0f : d > 1.0f ? 1.0f : d) * (d < 5.0f ? 170.0f : 90.0f)) << 24 | 0xE8F2FFu;
        }
    *n = N;
    *size = g_sr * 0.95f * g_k;
    *x = (g_sx + g_kx * g_sr * 0.62f) * g_k - *size / 2;
    *y = (g_sy + g_ky * g_sr * 0.62f) * g_k - *size / 2;
    return px;
}
