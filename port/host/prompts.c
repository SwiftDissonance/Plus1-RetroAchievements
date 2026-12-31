/* Button prompts that follow CIRCLE/CROSS (see prompts.h).
 *
 * PSP2i draws its HUD and menu prompts ("Action Menu" with its Square badge,
 * the Circle badge by the camera arrow, ...) from one 256x256 sheet of
 * pill-shaped badges: Square, Triangle, Circle and Cross side by side, each
 * 38x20 (the sheet the PPSSPP texture packs call menu_colour). The online
 * windows (Terms of Use, Notices, the matching server's "Lobby / Counter /
 * Sign Out") take round 10x10 buttons from a 256x512 icon sheet (the packs'
 * tall_icon_sheet_colour). With the swap on, the Circle and Cross pictures
 * trade places as a sheet is decoded. A sheet is known by a hash of its raw
 * texel bytes, so its palette (highlighted or not) and its address do not
 * matter.
 *
 * On a controller without the PlayStation's symbols, and on the keyboard, the pictures of the player's own
 * buttons (icons.h) are drawn over the game's instead: on the sheet, on its upscaled copy and on a texture
 * pack's replacement (whose places are the same, only larger). PLACES has where the buttons are.
 *
 * In text a button's symbol becomes a private letter (U+E000 on: the button, its picture) as the game picks the
 * picture of the letter; the font then draws what is on that button in the symbol's place (psp_font_set_icons).
 * The game keeps letters by their code, so a change of controller shows at once.
 *
 * PSP2I_PROMPT_LOG=1 lists every texture of the candidate sizes once (address,
 * size, format, hash): how a sheet is found for this table. PSP2I_PROMPT_LOG=2 also
 * saves each as logs/prompt_<hash>.ppm (the decoded colours; 32 to 1024 texels a side when logging). */
#include "prompts.h"

#include "icons.h"
#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/font.h>
#include <psprecomp/mem.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XXH_INLINE_ALL
#include "../third_party/xxhash/xxhash.h"

const uint8_t *psp_gpu_mem_view(uint32_t addr, uint32_t len);   /* psprecomp gpu.c */

typedef struct { int x, y, w, h; } rect;
typedef struct {
    uint32_t w, h;
    int psm;
    uint32_t hash;                     /* XXH32 (seed 0) of the raw texel bytes, bufw x h */
    rect circle, cross;                /* same size */
} prompt_sheet;

static const prompt_sheet SHEETS[] = {
    /* the badge sheet (CLUT8): Square at x 0, Triangle 52, Circle 104, Cross 156; y 32..51 */
    { 256, 256, 5, 0x90DE9125u, { 104, 32, 38, 20 }, { 156, 32, 38, 20 } },
    /* the icon sheet (CLUT8): round Circle at 147,55 and Cross at 147,67 */
    { 256, 512, 5, 0x596FE174u, { 147, 55, 10, 10 }, { 147, 67, 10, 10 } },
    /* the character creation sheet (CLUT8, the English patch's): round Circle at 129,139 and Cross at 65,139 (the
       "Select / Return / Enter" prompts at the bottom of the creation screens; found with PSP2I_PROMPT_LOG=2) */
    { 512, 256, 5, 0xB587EC55u, { 129, 139, 14, 14 }, { 65, 139, 14, 14 } },
};

/* Where the buttons are on the sheets, in their texels. x, y, w, h: cleared with the colour at bx, by; then the
 * picture, its shape r to each side of cx, cy (never over bx, by: an upscaled sheet is drawn on twice). SIGN: only what is on the button, w x h large, in the old colour. */
enum { ROUND, BOX, SIGN };   /* ROUND: a disc is cleared, inside the badge's ring */
static const struct { uint8_t sheet, button, how; float x, y, w, h, bx, by, cx, cy, r; } PLACES[] = {
#define PILL(b, x) { 0, b, ROUND, x + 20.4f, 34.1f, 15.2f, 15.2f, x + 10.0f, 42.0f, x + 28.0f, 41.7f, 7.4f }
    PILL(PB_SQUARE, 0), PILL(PB_TRIANGLE, 52), PILL(PB_CIRCLE, 104), PILL(PB_CROSS, 156),
    { 0, PB_SQUARE,   BOX,  183, 3, 11, 12,  197, 5,  188.8f, 9.2f, 5.0f },     /* Square and Triangle on one badge */
    { 0, PB_TRIANGLE, BOX,  194, 7, 12, 11,  197, 5,  200.3f, 12.6f, 5.0f },
    { 0, PB_TRIANGLE, BOX,  113, 76, 13, 11, 111, 81, 119.3f, 81.6f, 5.0f },
    { 0, PB_L,        SIGN, 76, 60, 6, 7,    75, 66,  0, 0, 0 },
    { 0, PB_R,        SIGN, 108, 60, 6, 7,   107, 60, 0, 0, 0 },
    { 0, PB_SELECT,   SIGN, 168, 60, 24, 7,  166, 60, 0, 0, 0 },
    { 1, PB_CIRCLE,   BOX,  146, 54, 12, 12, 146, 54, 152, 60, 5.0f },
    { 1, PB_CROSS,    BOX,  146, 66, 12, 12, 146, 66, 152, 72, 5.0f },
    { 1, PB_L,        SIGN, 39, 2, 7, 8,     38, 3,   0, 0, 0 },
    { 1, PB_R,        SIGN, 51, 2, 7, 8,     50, 3,   0, 0, 0 },
    { 1, PB_L,        SIGN, 33, 15, 17, 9,   32, 16,  0, 0, 0 },
    { 1, PB_R,        SIGN, 33, 29, 17, 9,   32, 30,  0, 0, 0 },
    { 1, PB_L,        SIGN, 125, 267, 11, 10, 124, 271, 0, 0, 0 },
    { 1, PB_R,        SIGN, 151, 267, 11, 10, 150, 271, 0, 0, 0 },
    { 1, PB_L,        SIGN, 177, 267, 11, 10, 176, 271, 0, 0, 0 },
    { 1, PB_R,        SIGN, 203, 267, 11, 10, 202, 271, 0, 0, 0 },
    { 1, PB_SELECT,   SIGN, 4, 279, 25, 6,   3, 282,  0, 0, 0 },
    { 1, PB_START,    SIGN, 36, 279, 25, 6,  35, 282, 0, 0, 0 },
    { 2, PB_CIRCLE,   BOX,  129, 139, 14, 14, 129, 139, 136, 146, 6.5f },
    { 2, PB_CROSS,    BOX,  65, 139, 14, 14, 65, 139, 72, 146, 6.5f },
};

static int g_icon[PB_N], g_any;
/* What is on each button, alone: 255 alpha where it shows; its place in there. */
static struct { uint32_t px[ICON_SIZE * ICON_SIZE]; int x, y, w, h; } g_sign[PB_N];

static void sign_make(int b) {
    static uint8_t a[ICON_SIZE * ICON_SIZE];
    memset(&g_sign[b], 0, sizeof g_sign[b]);
    if (!icon_sign(g_icon[b], a)) return;
    int x0 = ICON_SIZE, y0 = ICON_SIZE, x1 = -1, y1 = -1;
    for (int i = 0; i < ICON_SIZE * ICON_SIZE; i++) {
        g_sign[b].px[i] = (uint32_t)a[i] << 24 | 0xFFFFFFu;
        if (a[i] < 40) continue;
        const int x = i % ICON_SIZE, y = i / ICON_SIZE;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    g_sign[b].x = x0; g_sign[b].y = y0; g_sign[b].w = x1 + 1 - x0; g_sign[b].h = y1 + 1 - y0;
}

int prompts_set_icons(const int icon[PB_N]) {
    if (!memcmp(g_icon, icon, sizeof g_icon)) return 0;
    memcpy(g_icon, icon, sizeof g_icon);
    g_any = 0;
    for (int b = 0; b < PB_N; b++) { sign_make(b); g_any |= icon[b] > 0; }
    return 1;
}

/* A sign's strength at x, y of a w x h place it is fitted into (a low one, as "-", is not blown up to fill it). */
static float sign_at(int b, float x, float y, float w, float h) {
    const float kx = (float)g_sign[b].w / w, ky = (g_sign[b].h < 24 ? 24.0f : (float)g_sign[b].h) / h, k = kx > ky ? kx : ky;
    const float sx = (float)g_sign[b].x + (float)g_sign[b].w / 2 + (x - w / 2) * k, sy = (float)g_sign[b].y + (float)g_sign[b].h / 2 + (y - h / 2) * k;
    return (float)(icon_sample(g_sign[b].px, sx, sy, k) >> 24) / 255.0f;
}

static int bright(uint32_t c) {                   /* RGBA8: 0xAABBGGRR */
    const int r = (int)(c & 255), g = (int)(c >> 8 & 255), b = (int)(c >> 16 & 255);
    return (r > g ? (r > b ? r : b) : (g > b ? g : b)) * (int)(c >> 24) / 255;
}

static uint32_t blend(uint32_t under, uint32_t c, float t) {   /* RGBA8, c's own alpha aside: t */
    const float a = (float)(under >> 24) / 255.0f, ca = (float)(c >> 24) / 255.0f, ka = a + (ca - a) * t;
    uint32_t o = (uint32_t)(ka * 255.0f + 0.5f) << 24;
    if (ka <= 0.0f) return under & 0xFFFFFFu;
    const float k = ca * t / ka;                  /* the colours by how much of each is seen */
    for (int sh = 0; sh < 24; sh += 8) {
        const float u = (float)(under >> sh & 255), v = (float)(c >> sh & 255);
        o |= (uint32_t)(u + (v - u) * k + 0.5f) << sh;
    }
    return o;
}

int prompts_draw(uint32_t sheet, uint32_t *px, int w, int h) {
    const int s = (int)(sheet & 255) - 1;
    if (!g_any || s < 0 || s >= (int)(sizeof SHEETS / sizeof SHEETS[0])) return 0;
    const float light = (float)(sheet >> 8 & 255) / 255.0f, alpha = (float)(sheet >> 16 & 255) / 255.0f;
    const float kx = (float)w / (float)SHEETS[s].w, ky = (float)h / (float)SHEETS[s].h;
    int drew = 0;
    for (size_t i = 0; i < sizeof PLACES / sizeof PLACES[0]; i++) {
        const int b = PLACES[i].button, icon = g_icon[b], how = PLACES[i].how;
        if (PLACES[i].sheet != s || icon <= 0) continue;
        const float bx = PLACES[i].x * kx, by = PLACES[i].y * ky, bw = PLACES[i].w * kx, bh = PLACES[i].h * ky;
        const uint32_t *art = icon_picture(icon);
        if (!art || (how == SIGN && (!g_sign[b].w || (PLACES[i].w < 7 && g_sign[b].w * 5 > g_sign[b].h * 7)))) continue;   /* no room for two letters */
        const int x0 = (int)floorf(bx + 0.01f), y0 = (int)floorf(by + 0.01f), x1 = (int)ceilf(bx + bw - 0.01f), y1 = (int)ceilf(by + bh - 0.01f);
        const int px0 = (int)((PLACES[i].bx + 0.5f) * kx), py0 = (int)((PLACES[i].by + 0.5f) * ky);
        if (x0 < 0 || y0 < 0 || x1 > w || y1 > h || px0 >= w || py0 >= h) continue;
        const uint32_t base = px[(size_t)py0 * (size_t)w + (size_t)px0];
        uint32_t ink = base;
        if (how == SIGN) {                        /* the old letters' colour: the mean of what differs clearly from the place around them */
            int most = 0;
            unsigned sum[4] = { 0 }, n = 0;
            for (int pass = 0; pass < 2; pass++)
                for (int y = y0; y < y1; y++)
                    for (int x = x0; x < x1; x++) {
                        const uint32_t c = px[(size_t)y * (size_t)w + (size_t)x];
                        const int d = abs(bright(c) - bright(base));
                        if (!pass) { if (d > most) most = d; continue; }
                        if (d * 2 <= most) continue;
                        n++;
                        for (int k = 0; k < 4; k++) sum[k] += c >> 8 * k & 255;
                    }
            if (!n) continue;
            ink = 0;
            for (int k = 0; k < 4; k++) ink |= (sum[k] / n) << 8 * k;
        }
        const int key = icon_is_key(icon) && how == ROUND;            /* a square in the ring: smaller */
        const float cx = PLACES[i].cx * kx, cy = PLACES[i].cy * ky, r = PLACES[i].r * (key ? 0.78f : 1.0f);
        const float k = (float)ICON_SIZE * 0.75f / (2.0f * r), sx = k / kx, sy = k / ky;   /* what shows is 3/4 of the picture */
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                uint32_t *p = px + (size_t)y * (size_t)w + (size_t)x;
                const float fx = (float)x + 0.5f, fy = (float)y + 0.5f;
                if (how == SIGN) {
                    *p = blend(base, ink, sign_at(b, (fx - bx) / kx, (fy - by) / ky, PLACES[i].w, PLACES[i].h));
                    continue;
                }
                float in = 1.0f;
                if (how == ROUND) {
                    const float dx = (fx - cx) / kx, dy = (fy - cy) / ky;
                    in = (PLACES[i].w / 2 - sqrtf(dx * dx + dy * dy)) * kx + 0.5f;
                    in = in < 0.0f ? 0.0f : in > 1.0f ? 1.0f : in;
                }
                uint32_t c = blend(*p, base, in);
                const uint32_t a = icon_sample(art, ICON_SIZE / 2 + (fx - cx) * sx, ICON_SIZE / 2 + (fy - cy) * sy, sx > sy ? sx : sy);
                if (a >> 24) {
                    uint32_t v = (uint32_t)(alpha * 255.0f + 0.5f) << 24;
                    for (int n = 0; n < 3; n++) v |= (uint32_t)((float)(a >> 8 * n & 255) * light + 0.5f) << 8 * (2 - n);   /* the icon is ARGB, the sheet RGBA8 */
                    c = blend(c, v, (float)(a >> 24) / 255.0f);
                }
                *p = c;
            }
        drew = 1;
    }
    return drew;
}

/* How bright the sheet's own buttons are, and how solid (its palette can be a dimmed one): 1..255 each. */
static uint32_t sheet_light(int s, const uint32_t *px, int w) {
    int light = 0, alpha = 0;
    for (size_t i = 0; i < sizeof PLACES / sizeof PLACES[0]; i++) {
        if (PLACES[i].sheet != s || PLACES[i].how == SIGN) continue;
        for (int y = (int)PLACES[i].y; y < (int)(PLACES[i].y + PLACES[i].h); y++)
            for (int x = (int)PLACES[i].x; x < (int)(PLACES[i].x + PLACES[i].w); x++) {
                const uint32_t c = px[y * w + x];
                const int a = (int)(c >> 24), l = bright(c | 0xFF000000u);
                if (a > alpha) alpha = a;
                if (a > 32 && l > light) light = l;
            }
    }
    light = light * 5 / 4;                        /* nearly white is white */
    return (uint32_t)(light > 255 ? 255 : light) << 8 | (uint32_t)alpha << 16;
}

static int g_swap;
void prompts_set_swap(int on) { g_swap = on != 0; }
int  prompts_swap(void) { return g_swap; }

static const uint8_t BPP[16] = { 16, 16, 16, 32, 4, 8, 16, 32, 4, 8, 8, 0, 0, 0, 0, 0 };

static uint32_t raw_hash(const psp_gpu_state *st) {
    const uint32_t bpp = BPP[st->tex_psm & 15];
    if (!bpp || !st->tex_bufw) return 0;
    const uint32_t bytes = st->tex_bufw * st->tex_h * bpp / 8;
    const uint8_t *p = psp_gpu_mem_view(st->tex_addr, bytes);
    return p ? XXH32(p, bytes, 0) : 0;
}

static void swap_rects(uint32_t *px, int w, int h, rect a, rect b) {
    if (a.x < 0 || a.y < 0 || b.x < 0 || b.y < 0 || a.x + a.w > w || b.x + b.w > w || a.y + a.h > h || b.y + b.h > h) return;
    uint32_t row[64];
    if (a.w > 64) return;
    for (int y = 0; y < a.h; y++) {
        uint32_t *ra = px + (size_t)(a.y + y) * w + a.x, *rb = px + (size_t)(b.y + y) * w + b.x;
        memcpy(row, ra, (size_t)a.w * 4);
        memcpy(ra, rb, (size_t)a.w * 4);
        memcpy(rb, row, (size_t)a.w * 4);
    }
}

uint32_t prompts_fix_texture(const psp_gpu_state *st, uint32_t *px) {
    static int log = -1;
    if (log < 0) { const char *v = getenv("PSP2I_PROMPT_LOG"); log = v ? (atoi(v) >= 2 ? 2 : 1) : 0; }
    const int w = (int)st->tex_w, h = (int)st->tex_h;
    if (log ? (w < 32 || h < 32 || w > 1024 || h > 1024) : (w < 128 || h < 128 || w > 512 || h > 512)) return 0;
    int may = log;
    for (size_t i = 0; i < sizeof SHEETS / sizeof SHEETS[0]; i++) may |= (uint32_t)w == SHEETS[i].w && (uint32_t)h == SHEETS[i].h && st->tex_psm == SHEETS[i].psm;
    if (!may) return 0;
    const uint32_t hash = raw_hash(st);
    if (log) {
        static uint32_t seen[512];
        static int nseen;
        int known = 0;
        for (int i = 0; i < nseen; i++) if (seen[i] == hash) known = 1;
        if (!known && nseen < 512) {
            seen[nseen++] = hash;
            fprintf(stderr, "prompts: texture 0x%08X %dx%d psm %d bufw %u swz %d raw hash %08X\n",
                    st->tex_addr, w, h, st->tex_psm, st->tex_bufw, st->tex_swz, hash);
            if (log == 2) {
                char path[64];
                snprintf(path, sizeof path, "logs/prompt_%08X.ppm", hash);
                FILE *f = fopen(path, "wb");
                if (f) {
                    fprintf(f, "P6\n%d %d\n255\n", w, h);
                    for (int i = 0; i < w * h; i++) { const uint32_t c = px[i]; fputc((int)(c & 0xFF), f); fputc((int)(c >> 8 & 0xFF), f); fputc((int)(c >> 16 & 0xFF), f); }
                    fclose(f);
                }
            }
        }
    }
    for (size_t i = 0; i < sizeof SHEETS / sizeof SHEETS[0]; i++) {
        const prompt_sheet *s = &SHEETS[i];
        if ((uint32_t)w != s->w || (uint32_t)h != s->h || st->tex_psm != s->psm || hash != s->hash) continue;
        const uint32_t sheet = (uint32_t)(i + 1) | sheet_light((int)i, px, w);
        if (g_swap) swap_rects(px, w, h, s->circle, s->cross);
        prompts_draw(sheet, px, w, h);
        return sheet;
    }
    return 0;
}

/* ---- text ---- */

/* PSP2i's fetch of a letter's picture (list, letter, 0), called where it writes a text: S4 the text, 0x1A8(sp) the
 * place in it, S1 the letter once more, which it then puts on the list. [found 2026-12-31, 0x08AD2BBC] */
#define FN_LETTER_PICTURE 0x08AD2DDCu
#define LETTERS 0xE000u      /* + the button << 8 + its picture; below the codes the game uses itself (U+F600 on) */

static const uint16_t SYMBOL[PB_R + 1] = { 0x25CB, 0x00D7, 0x25B3, 0x25A1, 'L', 'R' };

static int is_code(uint16_t c) { return c >= 0xF600 && c < 0xF900; }   /* the game's own: colours, sizes */
static int is_symbol(uint16_t c) { return (c >= 0x2190 && c < 0x2700) || c == 0x00D7 || (c >= 0x3003 && c < 0x3020); }
static int is_word(uint16_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '%' || (c >= 0xFF10 && c < 0xFF5B); }

uint16_t prompts_letter(const uint16_t *s, int at) {
    const uint16_t c = s[at];
    int b = 0;
    if (!g_any) return c;
    while (b <= PB_R && SYMBOL[b] != c) b++;
    if (b > PB_R || g_icon[b] <= 0 || g_icon[b] > 255 || !g_sign[b].w) return c;
    int i = at - 1, n = at + 1;
    while (i >= 0 && is_code(s[i])) i--;
    while (is_code(s[n])) n++;
    const uint16_t before = i >= 0 ? s[i] : 0, after = s[n];
    if (b >= PB_L) {                              /* a letter: only as "L button" */
        static const char *const WORD = " button";
        if (is_word(before) || g_sign[b].w > g_sign[b].h) return c;   /* its place is one letter wide */
        for (int k = 0; WORD[k]; k++) if ((s[n + k] | (k ? 0x20 : 0)) != WORD[k]) return c;
    } else {
        if (!before && !after) return c;          /* alone: a letter of a keyboard, or somebody's name */
        if (is_symbol(before) || is_symbol(after)) return c;          /* a table of them */
        if (is_word(before)) return c;
        if (b == PB_CROSS) {                      /* "x3": how many */
            int m = n;
            while (s[m] == ' ') m++;
            if (is_word(after) || (s[m] >= '0' && s[m] <= '9')) return c;
        }
    }
    return (uint16_t)(LETTERS | (uint32_t)b << 8 | (uint32_t)g_icon[b]);
}

static void hook_letter_picture(void (*original)(void)) {
    uint32_t *r = psp_cpu.r;
    const uint16_t c = (uint16_t)r[PSP_REG_A1];
    if (g_any && (c == 0x25CB || c == 0x00D7 || c == 0x25B3 || c == 0x25A1 || c == 'L' || c == 'R')) {
        enum { BACK = 24, ON = 24 };              /* as much of the text as it takes: codes come in between */
        const uint32_t text = r[PSP_REG_S0 + 4], at = psp_read32(r[PSP_REG_SP] + 0x1A8u);
        if (at < 4096 && text >= 0x08800000u && text < 0x0C000000u && psp_read16(text + 2 * at) == c && (uint16_t)r[PSP_REG_S0 + 1] == c) {
            uint16_t s[BACK + ON + 1];
            const uint32_t from = at > BACK ? at - BACK : 0;
            int n = 0;
            for (uint32_t i = from; i < at + ON; i++) if ((s[n++] = psp_read16(text + 2 * i)) == 0) break;
            s[n] = 0;
            const uint16_t to = prompts_letter(s, (int)(at - from));
            if (to != c) r[PSP_REG_A1] = r[PSP_REG_S0 + 1] = to;
        }
    }
    original();
}

/* The font asks for a private letter: the symbol whose measures it has (out NULL), or its picture, w x h of 0..15. */
static uint32_t icon_letter(uint32_t code, uint8_t *out, int w, int h) {
    if (code < LETTERS || code >= LETTERS + ((PB_R + 1u) << 8)) return 0;
    const int b = (int)(code - LETTERS) >> 8;
    if (out) {
        const int now = g_icon[b] == (int)(code & 255);          /* always, but for a letter from before a change */
        for (int y = 0; now && y < h; y++)
            for (int x = 0; x < w; x++) out[y * w + x] = (uint8_t)(sign_at(b, (float)x + 0.5f, (float)y + 0.5f, (float)w, (float)h) * 15.0f + 0.5f);
    }
    return SYMBOL[b];
}

int prompts_text_on(void) { return psp_hook_hookable(FN_LETTER_PICTURE); }

void prompts_text_init(void) {
    psp_font_set_icons(icon_letter);
    psp_hook_set(FN_LETTER_PICTURE, hook_letter_picture);
}
