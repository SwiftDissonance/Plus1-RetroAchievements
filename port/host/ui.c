/* The drawing kit of the port's own windows (ui.h). MIT License (see LICENSE at the repository root). */
#include "ui.h"

#include "icons.h"
#include "key_bind.h"
#include "winkeys.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb/stb_truetype.h"
#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

extern const uint8_t ui_font_medium[], ui_font_bold[];   /* third_party/mplus/mplus_rounded.c */

ui ui_on(menu_image *im) { const ui u = { im, (float)im->w / 480.0f }; return u; }

/* ---- pixels --------------------------------------------------------------- */

/* c over *p, its alpha times cov (0..256). A layer keeps its own alpha (not premultiplied: its rows are
 * blended by the renderers' "source alpha"); a picture is solid. */
static void over(uint32_t *p, uint32_t c, unsigned cov, int layer) {
    const unsigned a = ((c >> 24) * cov + 128) >> 8;
    if (!a) return;
    const uint32_t d = *p;
    const unsigned da = layer ? d >> 24 : 255u;
    if (a >= 255 || !da) { *p = (layer ? a << 24 : 0xFF000000u) | (c & 0xFFFFFFu); return; }
    const unsigned k = da * (255 - a) / 255, o = a + k;   /* what is left of *p; the alpha of both */
    uint32_t out = o << 24;
    for (int sh = 0; sh < 24; sh += 8)
        out |= (((c >> sh & 255u) * a + (d >> sh & 255u) * k + o / 2) / o) << sh;
    *p = out;
}

/* c evenly over n pixels: what is under it is mostly one colour, so the last sum is kept. */
static void span(uint32_t *p, int n, uint32_t c, int layer) {
    uint32_t was = 0, is = 0;
    int have = 0;
    for (int i = 0; i < n; i++) {
        if (!have || p[i] != was) { was = p[i]; is = was; over(&is, c, 256, layer); have = 1; }
        p[i] = is;
    }
}

static uint32_t mix(uint32_t a, uint32_t b, float t) {
    uint32_t o = 0;
    const int k = (int)(t * 256.0f);
    for (int sh = 0; sh < 32; sh += 8) {
        const int x = (int)(a >> sh & 255u), y = (int)(b >> sh & 255u);
        o |= (uint32_t)(x + (y - x) * k / 256) << sh;
    }
    return o;
}

static unsigned cover(float d) {   /* d: pixels inside (+) or outside (-) the edge */
    const float c = d + 0.5f;
    return c <= 0.0f ? 0u : c >= 1.0f ? 256u : (unsigned)(c * 256.0f);
}

static float lesser(float a, float b) { return a < b ? a : b; }

/* How far inside a box a point is; cut: the corners are cut, else round. */
typedef struct { float x, y, w, h, c[4]; int cut; } shape;   /* c: tl, tr, br, bl */
static float inside(const shape *b, float px, float py) {
    const float l = px - b->x, r = b->x + b->w - px, t = py - b->y, d = b->y + b->h - py;
    float in = lesser(lesser(l, r), lesser(t, d));
    const float c = b->c[t < d ? (l < r ? 0 : 1) : (l < r ? 3 : 2)];
    if (c <= 0.0f) return in;
    const float ex = l < r ? l : r, ey = t < d ? t : d;
    if (b->cut) return lesser(in, (ex + ey - c) * 0.70710678f);
    if (ex < c && ey < c) in = c - sqrtf((c - ex) * (c - ex) + (c - ey) * (c - ey));
    return in;
}

static void box(const ui *u, const shape *b, uint32_t top, uint32_t bot, uint32_t edge, float bw) {
    menu_image *im = u->im;
    float big = bw;
    for (int i = 0; i < 4; i++) if (b->c[i] > big) big = b->c[i];
    if (b->w <= 0.0f || b->h <= 0.0f) return;
    const int m = (int)big + 2, y0 = (int)floorf(b->y) - 1, y1 = (int)ceilf(b->y + b->h) + 1,
              x0 = (int)floorf(b->x) - 1, x1 = (int)ceilf(b->x + b->w) + 1;
    for (int y = y0 < 0 ? 0 : y0; y < y1 && y < im->h; y++) {
        float t = ((float)y + 0.5f - b->y) / b->h;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        const uint32_t c = top == bot ? top : mix(top, bot, t);
        const int plain = y > y0 + m && y < y1 - m;       /* between the corners: only the two ends need sums */
        uint32_t *row = im->px + (size_t)y * (size_t)im->w;
        if (!plain && bw > 0.0f && !(c >> 24) && !(edge >> 24)) continue;
        /* a row through the corners: past them it is even too, except in the edge itself */
        const int even = !plain && (float)y + 0.5f - b->y > bw + 1.0f && b->y + b->h - (float)y - 0.5f > bw + 1.0f;
        for (int x = x0 < 0 ? 0 : x0; x < x1 && x < im->w; x++) {
            if ((plain || even) && x > x0 + m && x < x1 - m) {
                const int to = x1 - m < im->w ? x1 - m : im->w;
                if (c >> 24) span(row + x, to - x, c, im->layer);
                x = to;
                if (x >= im->w) break;
            }
            const float d = inside(b, (float)x + 0.5f, (float)y + 0.5f);
            const unsigned all = cover(d);
            if (!all) continue;
            if (bw <= 0.0f) { over(row + x, c, all, im->layer); continue; }
            const unsigned in = cover(d - bw);
            if (in) over(row + x, c, in, im->layer);
            if (all > in) over(row + x, edge, all - in, im->layer);
        }
    }
}

void ui_box(const ui *u, float x, float y, float w, float h, float tl, float tr, float br, float bl,
            uint32_t top, uint32_t bot, uint32_t edge, float bw) {
    const float s = u->s;
    const shape b = { x * s, y * s, w * s, h * s, { tl * s, tr * s, br * s, bl * s }, 1 };
    box(u, &b, top, bot, edge, bw > 0.0f ? (bw * s < 1.0f ? 1.0f : bw * s) : 0.0f);
}

void ui_round(const ui *u, float x, float y, float w, float h, float r, uint32_t top, uint32_t bot, uint32_t edge, float bw) {
    const float s = u->s;
    r = lesser(r, lesser(w, h) / 2.0f);
    const shape b = { x * s, y * s, w * s, h * s, { r * s, r * s, r * s, r * s }, 0 };
    box(u, &b, top, bot, edge, bw > 0.0f ? (bw * s < 1.0f ? 1.0f : bw * s) : 0.0f);
}

void ui_ring(const ui *u, float cx, float cy, float r, float bw, uint32_t c) {
    ui_round(u, cx - r, cy - r, 2 * r, 2 * r, r, 0, 0, c, bw);
}

void ui_dim(const ui *u, uint32_t c) {
    for (int y = 0; y < u->im->h; y++) span(u->im->px + (size_t)y * (size_t)u->im->w, u->im->w, c, u->im->layer);
}

void ui_line(const ui *u, float x0, float y0, float x1, float y1, float w, uint32_t c) {
    menu_image *im = u->im;
    const float s = u->s, r = (w * s < 1.0f ? 1.0f : w * s) / 2.0f;
    x0 *= s; y0 *= s; x1 *= s; y1 *= s;
    const float dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
    const int ax = (int)(lesser(x0, x1) - r) - 1, ay = (int)(lesser(y0, y1) - r) - 1,
              bx = (int)(-lesser(-x0, -x1) + r) + 2, by = (int)(-lesser(-y0, -y1) + r) + 2;
    for (int y = ay < 0 ? 0 : ay; y < by && y < im->h; y++)
        for (int x = ax < 0 ? 0 : ax; x < bx && x < im->w; x++) {
            const float px = (float)x + 0.5f - x0, py = (float)y + 0.5f - y0;
            float t = len > 0.0f ? (px * dx + py * dy) / len : 0.0f;
            t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
            const float ex = px - t * dx, ey = py - t * dy;
            over(im->px + (size_t)y * (size_t)im->w + x, c, cover(r - sqrtf(ex * ex + ey * ey)), im->layer);
        }
}

void ui_tri(const ui *u, float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c) {
    menu_image *im = u->im;
    const float s = u->s, X[3] = { x0 * s, x1 * s, x2 * s }, Y[3] = { y0 * s, y1 * s, y2 * s };
    const float turn = (X[1] - X[0]) * (Y[2] - Y[0]) - (Y[1] - Y[0]) * (X[2] - X[0]) < 0.0f ? -1.0f : 1.0f;
    const int ax = (int)lesser(X[0], lesser(X[1], X[2])) - 1, ay = (int)lesser(Y[0], lesser(Y[1], Y[2])) - 1,
              bx = (int)-lesser(-X[0], lesser(-X[1], -X[2])) + 2, by = (int)-lesser(-Y[0], lesser(-Y[1], -Y[2])) + 2;
    for (int y = ay < 0 ? 0 : ay; y < by && y < im->h; y++)
        for (int x = ax < 0 ? 0 : ax; x < bx && x < im->w; x++) {
            float in = 1e9f;
            for (int i = 0; i < 3; i++) {
                const int j = (i + 1) % 3;
                const float ex = X[j] - X[i], ey = Y[j] - Y[i], l = sqrtf(ex * ex + ey * ey);
                if (l > 0.0f) in = lesser(in, turn * (ex * ((float)y + 0.5f - Y[i]) - ey * ((float)x + 0.5f - X[i])) / l);
            }
            over(im->px + (size_t)y * (size_t)im->w + x, c, cover(in), im->layer);
        }
}

/* ---- the windows' look ---------------------------------------------------- */

void ui_panel(const ui *u, float x, float y, float w, float h) {
    ui_box(u, x, y, w, h, 0, 7, 0, 7, 0xE6123158u, 0xE6081A36u, UI_EDGE, 0.8f);
    ui_box(u, x + 1.7f, y + 1.7f, w - 3.4f, h - 3.4f, 0, 6.3f, 0, 6.3f, 0, 0, 0x50306090u, 0.5f);
}
void ui_title(const ui *u, float x, float y, float w, float h) {
    ui_box(u, x, y, w, h, 0, h / 2, 0, 0, 0xFF2F6CA8u, 0xFF173F70u, 0, 0);
    ui_box(u, x, y + h - 0.6f, w, 0.6f, 0, 0, 0, 0, UI_CYAN, UI_CYAN, 0, 0);
}
void ui_pick(const ui *u, float x, float y, float w, float h) {
    ui_box(u, x, y, w, h, 0, 3.5f, 0, 3.5f, 0xFF3A8FD8u, 0xFF1A559Cu, 0xFFBFE6FFu, 0.6f);
}

/* ---- text ----------------------------------------------------------------- */

#define FONT_CAP 0.73f                  /* the capitals' height of the letters' (both weights) */

static stbtt_fontinfo g_font[2];
static float g_unit[2];                 /* font units to letters 1 high */
static int fonts_ready(void) {
    static int state;
    if (!state) {
        const uint8_t *const data[2] = { ui_font_medium, ui_font_bold };
        state = 1;
        for (int i = 0; i < 2; i++) {
            if (!stbtt_InitFont(&g_font[i], data[i], 0)) state = -1;
            else g_unit[i] = stbtt_ScaleForMappingEmToPixels(&g_font[i], 1.0f);
        }
    }
    return state > 0;
}

static unsigned next_char(const char **s) {   /* one of UTF-8; a broken one counts as '?' */
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
    if (more > 0) c &= 0x3Fu >> more;
    for (; more > 0; more--, p++) {
        if ((*p & 0xC0) != 0x80) { more = -1; break; }
        c = c << 6 | (*p & 0x3Fu);
    }
    *s = (const char *)p;
    return more < 0 ? '?' : c;
}

/* Every letter once drawn, by font, size and letter. Full: all forgotten. (One thread draws.) */
typedef struct { int font, px, glyph, w, h, x, y; uint8_t *a; } letter;
#define LETTERS 1024
static letter g_letter[LETTERS];
static int g_letters;
static const letter *letter_get(int font, int px, int glyph) {
    unsigned k = ((unsigned)glyph * 31u + (unsigned)px * 1009u + (unsigned)font * 517u) % LETTERS;
    for (;; k = (k + 1) % LETTERS) {
        letter *l = &g_letter[k];
        if (!l->px) break;
        if (l->glyph == glyph && l->px == px && l->font == font) return l;
    }
    if (g_letters >= LETTERS * 3 / 4) {
        for (int i = 0; i < LETTERS; i++) if (g_letter[i].a) stbtt_FreeBitmap(g_letter[i].a, NULL);
        memset(g_letter, 0, sizeof g_letter);
        g_letters = 0;
        return letter_get(font, px, glyph);
    }
    letter *l = &g_letter[k];
    const float sc = g_unit[font] * (float)px / 16.0f;     /* px: in sixteenths */
    l->font = font; l->px = px; l->glyph = glyph;
    l->a = stbtt_GetGlyphBitmap(&g_font[font], sc, sc, glyph, &l->w, &l->h, &l->x, &l->y);
    g_letters++;
    return l;
}

/* Letters, with u NULL only measured. Returns the width in PSP pixels. */
static float text(const ui *u, int font, float size, float x, float y, const char *s, const char *end, uint32_t c) {
    float at = 0.0f;
    int before = 0;
    if (!fonts_ready()) return 0.0f;
    const float unit = g_unit[font] * size;
    while (*s && (!end || s < end)) {
        int g = stbtt_FindGlyphIndex(&g_font[font], (int)next_char(&s));
        if (!g) g = stbtt_FindGlyphIndex(&g_font[font], '?');
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&g_font[font], g, &adv, &lsb);
        if (before) at += (float)stbtt_GetGlyphKernAdvance(&g_font[font], before, g) * unit;
        if (u) {
            const letter *l = letter_get(font, (int)(size * u->s * 16.0f + 0.5f), g);
            menu_image *im = u->im;
            const int px = (int)floorf((x + at) * u->s + 0.5f) + l->x, py = (int)floorf((y + size * FONT_CAP) * u->s + 0.5f) + l->y;
            for (int j = 0; l->a && j < l->h; j++) {
                if (py + j < 0 || py + j >= im->h) continue;
                for (int i = 0; i < l->w; i++) {
                    const unsigned a = l->a[j * l->w + i];
                    if (a && px + i >= 0 && px + i < im->w) over(&im->px[(size_t)(py + j) * (size_t)im->w + px + i], c, a + (a >> 7), im->layer);
                }
            }
        }
        at += (float)adv * unit;
        before = g;
    }
    return at;
}

float ui_text(const ui *u, int font, float size, float x, float y, const char *s, uint32_t c) { return text(u, font, size, x, y, s, NULL, c); }
float ui_width(int font, float size, const char *s) { return text(NULL, font, size, 0, 0, s, NULL, 0); }
void ui_text_right(const ui *u, int font, float size, float x, float y, const char *s, uint32_t c) {
    ui_text(u, font, size, x - ui_width(font, size, s), y, s, c);
}
void ui_text_mid(const ui *u, int font, float size, float x, float y, const char *s, uint32_t c) {
    ui_text(u, font, size, x - ui_width(font, size, s) / 2, y, s, c);
}

void ui_text_cut(const ui *u, int font, float size, float x, float y, float max, const char *s, uint32_t c) {
    if (ui_width(font, size, s) <= max) { ui_text(u, font, size, x, y, s, c); return; }
    const float dots = ui_width(font, size, "...");
    const char *end = s;
    for (const char *p = s; *p;) {
        next_char(&p);
        if (text(NULL, font, size, 0, 0, s, p, 0) + dots > max) break;
        end = p;
    }
    while (end > s && end[-1] == ' ') end--;
    if (end > s) x += text(u, font, size, x, y, s, end, c);
    ui_text(u, font, size, x, y, "...", c);
}

int ui_wrap(int font, float size, float max, const char *s, const char **next) {
    const char *fit = s, *space = NULL;
    for (const char *p = s; ; ) {
        if (!*p) { *next = p; return (int)(p - s); }
        if (*p == '\n') { *next = p + 1; return (int)(p - s); }
        if (*p == ' ') space = p;
        next_char(&p);
        if (text(NULL, font, size, 0, 0, s, p, 0) > max && fit > s) break;
        fit = p;
    }
    if (*fit == ' ') space = fit;
    const char *end = space && space > s ? space : fit;
    *next = *end == ' ' ? end + 1 : end;
    return (int)(end - s);
}

/* ---- buttons -------------------------------------------------------------- */

static int g_kind, g_swap;
void ui_buttons(int kind, int swap) { g_kind = kind; g_swap = swap; }
int  ui_buttons_kind(void) { return g_kind; }

#define ICON_W 11.0f    /* what shows of an icon; around it is a sixth more */

static const char *button_name(int kind, int in, char *out, size_t cap) {
    if (kind != IC_KEYS) return icon_pad_name(kind, in);
    key_name((unsigned)in, out, cap);
    return out;
}
float ui_button_width(int kind, int in) {
    char n[24];
    if (kind == IC_KEYS ? icon_of_key((unsigned)in, 1) : icon_of_pad(kind, in)) return ICON_W;
    const float w = ui_width(UI_BOLD, 7.0f, button_name(kind, in, n, sizeof n)) + 6.0f;
    return w < 9.2f ? 9.2f : w;
}

void ui_icon(const ui *u, float cx, float cy, float size, int icon, float alpha, uint32_t tint) {
    const uint32_t *px = icon_picture(icon);
    menu_image *im = u->im;
    const float n = size * u->s * 4.0f / 3.0f, x0 = cx * u->s - n / 2, y0 = cy * u->s - n / 2, k = ICON_SIZE / n;
    const unsigned cov = (unsigned)(alpha * 256.0f);
    if (!px) return;
    for (int j = (int)y0 < 0 ? 0 : (int)y0; j < (int)(y0 + n) + 1 && j < im->h; j++)
        for (int i = (int)x0 < 0 ? 0 : (int)x0; i < (int)(x0 + n) + 1 && i < im->w; i++) {
            const uint32_t c = icon_sample(px, ((float)i + 0.5f - x0) * k, ((float)j + 0.5f - y0) * k, k);
            if (c >> 24) over(im->px + (size_t)j * (size_t)im->w + i, tint ? (c & 0xFF000000u) | (tint & 0xFFFFFFu) : c, cov, im->layer);
        }
}

float ui_button(const ui *u, float x, float y, int kind, int in) {
    const float w = ui_button_width(kind, in), cy = y + 3.4f;
    const uint32_t *px = icon_picture(kind == IC_KEYS ? icon_of_key((unsigned)in, 1) : icon_of_pad(kind, in));
    if (!px) {
        char n[24];
        ui_round(u, x, cy - 4.6f, w, 9.2f, 2.2f, 0xFF24517Eu, 0xFF122F54u, UI_EDGE, 0.6f);
        ui_text_mid(u, UI_BOLD, 7.0f, x + w / 2, cy - 7.0f * FONT_CAP / 2, button_name(kind, in, n, sizeof n), UI_WHITE);
        return w;
    }
    ui_icon(u, x + ICON_W / 2, cy, ICON_W, kind == IC_KEYS ? icon_of_key((unsigned)in, 1) : icon_of_pad(kind, in), 1.0f, 0);
    return w;
}

void ui_badge(const ui *u, float cx, float cy, float r, int got) {
    const float k = r / 8.5f;
    ui_round(u, cx - r, cy - r, 2 * r, 2 * r, 3.0f * k, got ? 0xFF8A6410u : 0xFF1A2C44u, got ? 0xFF4C3404u : 0xFF0C1A2Eu, got ? 0xFFFFE08Au : 0xFF4C6683u, 0.7f);
    const uint32_t c = got ? 0xFFFFD95Cu : 0xFF7F98B4u;
    if (got) {
        ui_box(u, cx - 3.6f * k, cy - 5.2f * k, 7.2f * k, 6.6f * k, 0, 0, 2.6f * k, 2.6f * k, 0xFFFFF0B0u, c, 0, 0);
        ui_ring(u, cx - 3.8f * k, cy - 3.0f * k, 2.0f * k, 0.8f * k, c);
        ui_ring(u, cx + 3.8f * k, cy - 3.0f * k, 2.0f * k, 0.8f * k, c);
        ui_box(u, cx - 0.8f * k, cy + 1.2f * k, 1.6f * k, 2.8f * k, 0, 0, 0, 0, c, c, 0, 0);
        ui_box(u, cx - 3.0f * k, cy + 3.6f * k, 6.0f * k, 1.8f * k, 0.6f * k, 0.6f * k, 0, 0, c, c, 0, 0);
    } else {
        ui_ring(u, cx, cy - 1.6f * k, 2.8f * k, 1.0f * k, c);
        ui_box(u, cx - 3.9f * k, cy - 0.8f * k, 7.8f * k, 5.8f * k, 0.6f * k, 0.6f * k, 0.6f * k, 0.6f * k, c, c, 0, 0);
        ui_box(u, cx - 0.5f * k, cy + 0.8f * k, 1.0f * k, 2.4f * k, 0, 0, 0, 0, 0xFF0C1A2Eu, 0xFF0C1A2Eu, 0, 0);
    }
}

void ui_prompts(const ui *u, float x, float y) {
    const int keys = g_kind == IC_KEYS;
    x += ui_button(u, x, y, g_kind, keys ? VK_RETURN : g_swap ? PADI_CROSS : PADI_CIRCLE) + 2.5f;
    x += ui_text(u, UI_REGULAR, 7.6f, x, y + 0.8f, "Accept", UI_TEXT) + 10.0f;
    x += ui_button(u, x, y, g_kind, keys ? VK_ESCAPE : g_swap ? PADI_CIRCLE : PADI_CROSS) + 2.5f;
    ui_text(u, UI_REGULAR, 7.6f, x, y + 0.8f, "Back", UI_TEXT);
}

/* The picture at x, y (its own pixels), smooth between them. */
static uint32_t sample(const uint32_t *px, int n, float x, float y) {
    x = x < 0.0f ? 0.0f : x > (float)(n - 1) ? (float)(n - 1) : x;
    y = y < 0.0f ? 0.0f : y > (float)(n - 1) ? (float)(n - 1) : y;
    const int i = (int)x, j = (int)y, i1 = i + 1 < n ? i + 1 : i, j1 = j + 1 < n ? j + 1 : j;
    return mix(mix(px[j * n + i], px[j * n + i1], x - (float)i), mix(px[j1 * n + i], px[j1 * n + i1], x - (float)i), y - (float)j);
}

void ui_badge_picture(const ui *u, float cx, float cy, float r, int got, const uint32_t *px, int n) {
    if (!px) { ui_badge(u, cx, cy, r, got); return; }
    menu_image *im = u->im;
    const float s = u->s, bw = 0.7f, c = 1.6f * r / 8.5f;
    ui_round(u, cx - r, cy - r, 2 * r, 2 * r, c + bw, 0xFF0C1A2Eu, 0xFF0C1A2Eu, got ? 0xFFFFE08Au : 0xFF4C6683u, bw);
    const float q = r - bw;
    const shape b = { (cx - q) * s, (cy - q) * s, 2 * q * s, 2 * q * s, { c * s, c * s, c * s, c * s }, 0 };
    const float k = (float)n / b.w, d = k > 1.0f ? k / 4.0f : 0.0f;   /* smaller than it is: the mean of four places in each pixel */
    for (int y = (int)b.y < 0 ? 0 : (int)b.y; y < (int)(b.y + b.h) + 1 && y < im->h; y++)
        for (int x = (int)b.x < 0 ? 0 : (int)b.x; x < (int)(b.x + b.w) + 1 && x < im->w; x++) {
            const unsigned a = cover(inside(&b, (float)x + 0.5f, (float)y + 0.5f));
            if (!a) continue;
            const float sx = ((float)x + 0.5f - b.x) * k - 0.5f, sy = ((float)y + 0.5f - b.y) * k - 0.5f;
            const uint32_t v = d > 0.0f ? mix(mix(sample(px, n, sx - d, sy - d), sample(px, n, sx + d, sy - d), 0.5f),
                                              mix(sample(px, n, sx - d, sy + d), sample(px, n, sx + d, sy + d), 0.5f), 0.5f) : sample(px, n, sx, sy);
            over(im->px + (size_t)y * (size_t)im->w + x, v, a, im->layer);
        }
}
