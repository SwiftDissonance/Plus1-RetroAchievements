/* Texture upscaling (see texscale.h).
 *
 * The rules are Hyllian's xBR, level 2, 2x (the algorithm is MIT-licensed,
 * Copyright (C) 2011-2016 Hyllian, notice in port/third_party/xbr/LICENSE; this is
 * our own implementation of it, not PPSSPP's xBRZ, which is GPL): for each corner of a source pixel E it
 * compares the colour distances along the two diagonals of the 4x4
 * neighbourhood; where an edge runs across the corner, that corner of E's 2x2
 * block is blended toward the colour on the far side of the edge -- more
 * strongly, and onto the neighbouring output pixels too, for shallow and
 * steep edges. Run twice for 4x.
 *
 * Corner rule: Hyllian's variant D (xBR-lv2's CornerD): an edge is not
 * smoothed across a corner where a straight edge simply carries on, so square
 * corners stay square (the inside corners of a T, the digits of the HUD)
 * instead of being rounded off as variant B did.
 *
 * Dominance: an edge is smoothed only where one diagonal is clearly the
 * edge, de * R < di (R = texscale_xbr_dominance() / 100; 1.00 is Hyllian's
 * de < di). Pixel art (the HUD, icons) keeps R 1: a stricter R leaves a
 * slash in steps. The font's anti-aliased letters are full of near-ties,
 * where R 1 blends into the notches between strokes (a rounder, softer
 * asterisk than PPSSPP's) and R 3 drops pixels and steps the diagonals, so
 * glyph sheets get R 2.
 *
 * Tip blend: where no edge is smoothed but the corner still leans one way,
 * xBR puts a faint pixel in that corner; Hyllian's 2x C code uses 64/256, which
 * after two passes fills a corner of the HUD's 0; 16 leaves the faint dot
 * PPSSPP shows (glyph sheets 32). The weights are XBR_TIP, XBR_GLYPH_TIP.
 *
 * Two levels (pixel art, XBR_CORNER > 0), as xBRZ is described: only a
 * dominant edge (de * 3.6 < di) gets xBR's line blends, which reach into the
 * neighbouring output pixels; an edge that is not dominant gets a plain blend
 * of its own corner (XBR_CORNER), and the tip blend keeps Hyllian's de <= di.
 * One level (glyph sheets, XBR_*_CORNER 0): R gates every blend, tips too.
 * Measured against PPSSPP (our comparison scripts):
 * the HUD's 2 keeps its deep inset (its grey notch texel no longer filled from
 * three sides), the 0 its square top-left corner and the faint dots in its
 * hole; the slash stays smooth.
 *
 * Colours are worked in premultiplied alpha, so the colour hidden under a
 * transparent texel (often garbage in game textures) never bleeds into an
 * edge, and transparency counts in the distance like brightness does. */
#include "texscale.h"

#include <stdlib.h>
#include <string.h>

/* Tuned in game against PPSSPP's shots (its 4xBRZ, Auto HDR off) on four
 * spots judged by eye: the "0" of the HUD's PP 220, the menu's asterisk and
 * "LAN/WIRELESS", the HUD name. */
#define XBR_DOMINANCE       360                /* x100: pixel art: two levels (below); 3.6 as xBRZ's dominant direction */
#define XBR_CORNER          128                /* of 256: pixel art's plain corner blend for a non-dominant edge */
#define XBR_TIP              16                /* of 256: the faint pixel in a corner (64, Hyllian's C code, fills the 0's hole corner) */
#define XBR_GLYPH_DOMINANCE 200                /* x100: glyph sheets, one level (1: a round asterisk, 3: aliased diagonals) */
#define XBR_GLYPH_CORNER      0
#define XBR_GLYPH_TIP        32

typedef struct { uint8_t r, g, b, a; } px4;

/* The distance xBR uses: luma weighted far above chroma, plus alpha. */
typedef struct { int16_t y, u, v, a; } yuva;

static yuva to_yuva(px4 c) {
    const int y = (77 * c.r + 150 * c.g + 29 * c.b) >> 8;
    yuva o;
    o.y = (int16_t)y;
    o.u = (int16_t)(((c.b - y) * 144) >> 8);
    o.v = (int16_t)(((c.r - y) * 183) >> 8);
    o.a = (int16_t)c.a;
    return o;
}

static int dist(const yuva *t, int a, int b) {
    const yuva p = t[a], q = t[b];
    return 48 * abs(p.y - q.y) + 7 * abs(p.u - q.u) + 6 * abs(p.v - q.v) + 48 * abs(p.a - q.a);
}

static int same(const px4 *s, int a, int b) { return memcmp(&s[a], &s[b], sizeof(px4)) == 0; }

static int dominance_env(const char *name, int dflt) {           /* tuning: 1.00 .. 8.00 */
    const char *e = getenv(name);
    int r = e ? (int)(atof(e) * 100.0 + 0.5) : dflt;
    return r < 100 ? 100 : r > 800 ? 800 : r;
}

int texscale_xbr_dominance(int glyph) {
    static int r[2] = { -1, -1 };
    if (r[0] < 0) {
        r[0] = dominance_env("PSP2I_XBR_DOMINANCE", XBR_DOMINANCE);
        r[1] = dominance_env("PSP2I_XBR_GLYPH_DOMINANCE", XBR_GLYPH_DOMINANCE);
    }
    return r[glyph ? 1 : 0];
}

static int tip_env(const char *name, int dflt) {                /* tuning: 0 .. 128 (of 256) */
    const char *e = getenv(name);
    int t = e ? atoi(e) : dflt;
    return t < 0 ? 0 : t > 128 ? 128 : t;
}

int texscale_xbr_corner(int glyph) {
    static int c[2] = { -1, -1 };
    if (c[0] < 0) {
        c[0] = tip_env("PSP2I_XBR_CORNER", XBR_CORNER);
        c[1] = tip_env("PSP2I_XBR_GLYPH_CORNER", XBR_GLYPH_CORNER);
    }
    return c[glyph ? 1 : 0];
}

int texscale_xbr_tip(int glyph) {
    static int t[2] = { -1, -1 };
    if (t[0] < 0) {
        t[0] = tip_env("PSP2I_XBR_TIP", XBR_TIP);
        t[1] = tip_env("PSP2I_XBR_GLYPH_TIP", XBR_GLYPH_TIP);
    }
    return t[glyph ? 1 : 0];
}

static void blend(px4 *o, px4 c, int w) {           /* o += (c - o) * w / 256 */
    o->r = (uint8_t)(o->r + (((int)c.r - o->r) * w >> 8));
    o->g = (uint8_t)(o->g + (((int)c.g - o->g) * w >> 8));
    o->b = (uint8_t)(o->b + (((int)c.b - o->b) * w >> 8));
    o->a = (uint8_t)(o->a + (((int)c.a - o->a) * w >> 8));
}

enum { E_, A_, B_, C_, D_, F_, G_, H_, I_, F4_, I4_, H5_, I5_, C1_, G0_, NN };
/* where each neighbour sits for the bottom-right corner (toward I) */
static const int8_t OFF[NN][2] = {
    { 0, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 }, { -1, 0 }, { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 },
    { 2, 0 }, { 2, 1 }, { 0, 2 }, { 1, 2 }, { 1, -2 }, { -2, 1 },
};

/* One premultiplied w x h image to 2w x 2h. */
static px4 *xbr2_pm(const px4 *s, int w, int h) {
    const int R = texscale_xbr_dominance(0), TIP = texscale_xbr_tip(0), CW = texscale_xbr_corner(0);   /* the CPU path: not glyph sheets (but as their fallback) */
    px4 *d = (px4 *)malloc((size_t)w * h * 4 * sizeof *d);
    yuva *t = (yuva *)malloc((size_t)w * h * sizeof *t);
    if (!d || !t) { free(d); free(t); return NULL; }
    for (int i = 0; i < w * h; i++) t[i] = to_yuva(s[i]);
    /* the neighbour offsets and the 2x2 output positions for each corner: the
     * bottom-right one rotated 0..3 times by 90 degrees clockwise */
    int8_t off[4][NN][2];
    int pos[4][3];                                    /* main, left-2 and up-2 output pixels (0..3, row-major) */
    for (int r = 0; r < 4; r++) {
        for (int k = 0; k < NN; k++) {
            int dx = OFF[k][0], dy = OFF[k][1];
            for (int q = 0; q < r; q++) { const int t0 = dx; dx = -dy; dy = t0; }
            off[r][k][0] = (int8_t)dx; off[r][k][1] = (int8_t)dy;
        }
        static const int8_t base[3][2] = { { 1, 1 }, { 0, 1 }, { 1, 0 } };   /* E3, E2, E1 */
        for (int j = 0; j < 3; j++) {
            int px = base[j][0], py = base[j][1];
            for (int q = 0; q < r; q++) { const int t0 = px; px = 1 - py; py = t0; }
            pos[r][j] = py * 2 + px;
        }
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int e = y * w + x;
            px4 out[4] = { s[e], s[e], s[e], s[e] };
            for (int r = 0; r < 4; r++) {
                int n[NN];
                for (int k = 0; k < NN; k++) {
                    int xx = x + off[r][k][0], yy = y + off[r][k][1];
                    xx = xx < 0 ? 0 : xx >= w ? w - 1 : xx;
                    yy = yy < 0 ? 0 : yy >= h ? h - 1 : yy;
                    n[k] = yy * w + xx;
                }
                const int E = n[E_], B = n[B_], C = n[C_], D = n[D_], F = n[F_], G = n[G_], H = n[H_], I = n[I_];
                if (same(s, E, H) || same(s, E, F)) continue;
                const int de = dist(t, E, C) + dist(t, E, G) + dist(t, I, n[H5_]) + dist(t, I, n[F4_]) + 4 * dist(t, H, F);
                const int di = dist(t, H, D) + dist(t, H, n[I5_]) + dist(t, F, n[I4_]) + dist(t, F, B) + 4 * dist(t, E, I);
#define EQ(a, b) (dist(t, (a), (b)) < 155)
                const int toward = dist(t, E, F) <= dist(t, E, H) ? F : H;
                px4 *m = &out[pos[r][0]], *l2 = &out[pos[r][1]], *u2 = &out[pos[r][2]];
                const int corner = (!same(s, F, n[F4_]) && !same(s, F, I)) || (!same(s, H, n[H5_]) && !same(s, H, I)) ||
                                   !same(s, H, G) || !same(s, F, C) || (EQ(B, n[C1_]) && EQ(D, n[G0_]));   /* variant D */
                const int edge = ((!EQ(F, B) && !EQ(H, D)) || (EQ(E, I) && !EQ(F, n[I4_]) && !EQ(H, n[I5_])) || EQ(E, G) || EQ(E, C)) && corner;
                if (edge && de * R < di * 100) {              /* a dominant edge: xBR's blends */
                    const int ke = dist(t, F, G), ki = dist(t, H, C);
                    const int ex2 = !same(s, E, C) && !same(s, B, C);   /* steep edge: may reach up */
                    const int ex3 = !same(s, E, G) && !same(s, D, G);   /* shallow edge: may reach left */
                    const int left = 2 * ke <= ki && ex3, up = ke >= 2 * ki && ex2;
                    if (left && up) { blend(m, s[toward], 224); blend(l2, s[toward], 64); *u2 = *l2; }
                    else if (left)  { blend(m, s[toward], 192); blend(l2, s[toward], 64); }
                    else if (up)    { blend(m, s[toward], 192); blend(u2, s[toward], 64); }
                    else            blend(m, s[toward], 128);
                } else if (CW && edge && de < di) {              /* two levels: an edge, not dominant */
                    blend(m, s[toward], CW);
                } else if (CW ? de <= di : de * R <= di * 100) {   /* a tip */
                    blend(m, s[toward], TIP);
                }
#undef EQ
            }
            px4 *o = &d[(size_t)(y * 2) * (w * 2) + x * 2];
            o[0] = out[0]; o[1] = out[1];
            o[w * 2] = out[2]; o[w * 2 + 1] = out[3];
        }
    free(t);
    return d;
}

static px4 *premultiply(const uint8_t *rgba, int n) {
    px4 *p = (px4 *)malloc((size_t)n * sizeof *p);
    if (!p) return NULL;
    for (int i = 0; i < n; i++) {
        const uint8_t *c = rgba + i * 4;
        const int a = c[3];
        p[i].r = (uint8_t)((c[0] * a + 127) / 255);
        p[i].g = (uint8_t)((c[1] * a + 127) / 255);
        p[i].b = (uint8_t)((c[2] * a + 127) / 255);
        p[i].a = (uint8_t)a;
    }
    return p;
}

static uint8_t *unpremultiply(px4 *p, int n) {
    uint8_t *o = (uint8_t *)p;                       /* in place: same layout */
    for (int i = 0; i < n; i++) {
        const px4 c = p[i];
        if (c.a == 0) { o[i * 4] = o[i * 4 + 1] = o[i * 4 + 2] = 0; o[i * 4 + 3] = 0; continue; }
        const int r = (c.r * 255 + c.a / 2) / c.a, g = (c.g * 255 + c.a / 2) / c.a, b = (c.b * 255 + c.a / 2) / c.a;
        o[i * 4]     = (uint8_t)(r > 255 ? 255 : r);
        o[i * 4 + 1] = (uint8_t)(g > 255 ? 255 : g);
        o[i * 4 + 2] = (uint8_t)(b > 255 ? 255 : b);
        o[i * 4 + 3] = c.a;
    }
    return o;
}

uint8_t *texscale_xbr2(const uint8_t *rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return NULL;
    px4 *p = premultiply(rgba, w * h);
    if (!p) return NULL;
    px4 *q = xbr2_pm(p, w, h);
    free(p);
    return q ? unpremultiply(q, w * h * 4) : NULL;
}

uint8_t *texscale_xbr4(const uint8_t *rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return NULL;
    px4 *p = premultiply(rgba, w * h);
    if (!p) return NULL;
    px4 *q = xbr2_pm(p, w, h);
    free(p);
    if (!q) return NULL;
    px4 *r = xbr2_pm(q, w * 2, h * 2);
    free(q);
    return r ? unpremultiply(r, w * h * 16) : NULL;
}

int texscale_glyph_sheet(const uint8_t *rgba, int w, int h) {
    if (!rgba || w < 8 || h < 8) return 0;
    const size_t n = (size_t)w * h;
    uint32_t col = 0;
    int have = 0, mx = 0;
    for (size_t i = 0; i < n; i++) {                 /* one colour wherever it shows */
        const uint8_t *p = rgba + i * 4;
        if (!p[3]) continue;
        const uint32_t c = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
        if (!have) { col = c; have = 1; }
        else if (c != col) return 0;
        if (p[3] > mx) mx = p[3];
    }
    if (!have || mx < 224) return 0;
    long part = 0, edge = 0;                          /* partial texels; those next to a transparent one */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int a = rgba[((size_t)y * w + x) * 4 + 3];
            if (!a || a >= mx) continue;
            part++;
            int t = 0;
            for (int dy = -1; dy <= 1 && !t; dy++)
                for (int dx = -1; dx <= 1 && !t; dx++) {
                    const int xx = x + dx, yy = y + dy;
                    t = xx < 0 || yy < 0 || xx >= w || yy >= h || !rgba[((size_t)yy * w + xx) * 4 + 3];
                }
            edge += t;
        }
    return part >= 32 && edge * 10 >= part * 9;
}

/* ---- in the background ----
 *
 * A 512x512 texture takes ~80 ms (256x256: ~18 ms) on one core, so the work
 * runs on TS_THREADS threads below normal priority, newest request first;
 * the renderer draws the original meanwhile and polls its ticket each time
 * it uses the texture. Tickets index a fixed table of slots. */
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <pthread.h>
#endif
#include <stdio.h>

#define TS_THREADS 3
#define TS_SLOTS   2048
enum { TS_FREE, TS_QUEUED, TS_WORKING, TS_DONE, TS_FAILED, TS_CANCELLED };

typedef struct {
    int state;
    int w, h;                      /* source size; the result is 4w x 4h */
    uint8_t *src, *img;
} ts_slot;

static struct {
    int on, init, started, quit;
    ts_slot s[TS_SLOTS];
    int stack[TS_SLOTS], n;        /* queued slots, newest on top */
    uint64_t done, refused;
#ifdef _WIN32
    CRITICAL_SECTION lk;
    CONDITION_VARIABLE cv;
#else
    pthread_mutex_t lk;
    pthread_cond_t cv;
#endif
} TS;                              /* off until texscale_enable (main.c: texture_scaling=) */

#ifdef _WIN32
static void ts_lock(void) { EnterCriticalSection(&TS.lk); }
static void ts_unlock(void) { LeaveCriticalSection(&TS.lk); }
static void ts_wait(void) { SleepConditionVariableCS(&TS.cv, &TS.lk, INFINITE); }
static void ts_wake(void) { WakeConditionVariable(&TS.cv); }
#else
static void ts_lock(void) { pthread_mutex_lock(&TS.lk); }
static void ts_unlock(void) { pthread_mutex_unlock(&TS.lk); }
static void ts_wait(void) { pthread_cond_wait(&TS.cv, &TS.lk); }
static void ts_wake(void) { pthread_cond_signal(&TS.cv); }
#endif

static void ts_run(void) {
    ts_lock();
    for (;;) {
        while (!TS.quit && !TS.n) ts_wait();
        if (TS.quit) break;
        const int i = TS.stack[--TS.n];
        ts_slot *s = &TS.s[i];
        if (s->state == TS_CANCELLED) { free(s->src); s->src = NULL; s->state = TS_FREE; continue; }
        s->state = TS_WORKING;
        uint8_t *src = s->src;
        const int w = s->w, h = s->h;
        ts_unlock();
        uint8_t *img = texscale_xbr4(src, w, h);
        ts_lock();
        free(src);
        s->src = NULL;
        if (s->state == TS_CANCELLED) { free(img); s->state = TS_FREE; }
        else { s->img = img; s->state = img ? TS_DONE : TS_FAILED; if (img) TS.done++; }
    }
    ts_unlock();
}
#ifdef _WIN32
static DWORD WINAPI ts_main(LPVOID a) { (void)a; ts_run(); return 0; }
#else
static void *ts_main(void *a) { (void)a; ts_run(); return NULL; }
#endif

static void ts_start(void) {                     /* lock held */
    if (TS.started) return;
    TS.started = 1;
    for (int i = 0; i < TS_THREADS; i++) {
#ifdef _WIN32
        HANDLE t = CreateThread(NULL, 0, ts_main, NULL, 0, NULL);
        if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); }
#else
        pthread_t t;
        if (pthread_create(&t, NULL, ts_main, NULL) == 0) pthread_detach(t);
#endif
    }
}

static void ts_init(void) {
    if (TS.init) return;
#ifdef _WIN32
    InitializeCriticalSection(&TS.lk);
    InitializeConditionVariable(&TS.cv);
#else
    pthread_mutex_init(&TS.lk, NULL);
    pthread_cond_init(&TS.cv, NULL);
#endif
    TS.init = 1;
}

void texscale_enable(int on) { TS.on = on != 0; }
int  texscale_enabled(void) { return TS.on; }

int texscale_submit(const uint8_t *rgba, int w, int h) {
    if (!TS.on || !rgba || w <= 0 || h <= 0 || w > 512 || h > 512) return -1;
    ts_init();
    ts_lock();
    int i = -1;
    for (int k = 0; k < TS_SLOTS && i < 0; k++) if (TS.s[k].state == TS_FREE) i = k;
    if (i < 0 || TS.n >= TS_SLOTS) { TS.refused++; ts_unlock(); return -1; }
    ts_slot *s = &TS.s[i];
    s->src = (uint8_t *)malloc((size_t)w * h * 4);
    if (!s->src) { TS.refused++; ts_unlock(); return -1; }
    memcpy(s->src, rgba, (size_t)w * h * 4);
    s->w = w; s->h = h; s->img = NULL; s->state = TS_QUEUED;
    TS.stack[TS.n++] = i;
    ts_start();
    ts_wake();
    ts_unlock();
    return i;
}

const uint8_t *texscale_poll(int ticket, int *w, int *h) {
    *w = *h = 0;
    if (ticket < 0 || ticket >= TS_SLOTS || !TS.init) return NULL;
    ts_lock();
    const ts_slot *s = &TS.s[ticket];
    const uint8_t *r = NULL;
    if (s->state == TS_QUEUED || s->state == TS_WORKING) *w = -1;
    else if (s->state == TS_DONE) { r = s->img; *w = s->w * 4; *h = s->h * 4; }
    ts_unlock();
    return r;
}

void texscale_release(int ticket) {
    if (ticket < 0 || ticket >= TS_SLOTS || !TS.init) return;
    ts_lock();
    ts_slot *s = &TS.s[ticket];
    if (s->state == TS_QUEUED || s->state == TS_WORKING) s->state = TS_CANCELLED;   /* the worker frees it */
    else if (s->state == TS_DONE || s->state == TS_FAILED) { free(s->img); s->img = NULL; s->state = TS_FREE; }
    ts_unlock();
}

void texscale_stats(uint64_t *done, uint64_t *refused) {
    if (done) *done = TS.done;
    if (refused) *refused = TS.refused;
}
