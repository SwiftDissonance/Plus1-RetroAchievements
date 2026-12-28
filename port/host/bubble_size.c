/* Smaller speech bubbles, text included (speech_bubbles=). MIT License. Ours.
 *
 * How the game does it (a bubble is one object; its fields):
 *  - +48 the text's top left corner where the bubble rests, +188 the speaker's place on the screen,
 *    +96 the opening and closing (0 to 1), +136 and +140 the letter sizes of the text and the name (12);
 *  - every frame the step (0x089CAA00) finds the place where the bubble is drawn (+216), writes the text
 *    there (0x089CBC78) and measures it: +224 for the frame, +56 for the place it takes. +56 keeps the
 *    bubble on the screen, off the other bubbles and centred. Then it writes the speaker's name;
 *  - the draw (one function for each of the three styles: speech, shout, thought) builds the frame and
 *    the tail around +216 and +224, with margins and outlines in fixed pixels.
 *
 * So the size cannot be one of the game's own numbers: the opening moves the bubble towards its speaker,
 * a smaller letter size leaves the margins, and the letters' widths are whole pixels. Here the game
 * builds the bubble as always and everything it builds is scaled around +216:
 *  - the letters and icons (small_text.c);
 *  - each corner of the frame and the tail, as it is handed to the display list;
 *  - +56 becomes the small size, so the game itself places the small bubble;
 *  - the tail is built towards a speaker moved away by the same factor, so that it points at the real one.
 * +96 is not touched: opening, closing, "too small to show" and all times are the game's.
 *
 * The three styles are used by everybody who talks in a bubble. The fourth class of the same family
 * (0x089C76D8, a fixed place on the screen, made by scripts) is left alone. */
#include "bubble_size.h"
#include "small_text.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <math.h>

#define FN_SET_TEXT  0x089CA124u   /* (bubble, text): copies and measures it */
#define FN_TEXT      0x089CBC78u   /* (bubble): 1 = it has text, measured */
#define FN_NAME      0x089CBDB0u   /* (bubble): shouts and thoughts */
#define FN_NAME_1    0x089C75BCu   /* the same for speech */
#define FN_RESERVE   0x089CABB0u   /* (bubble): the place other bubbles keep clear of */
#define FN_DRAW_1    0x089CAC9Cu   /* (bubble): speech, shout, thought */
#define FN_DRAW_2    0x089C5080u
#define FN_DRAW_3    0x089C5A50u
#define FN_VERTICES  0x08D79F8Cu   /* (kind, vertices of 20 bytes: x, y, colour, u, v; count) */
#define FN_TEXT_PUSH 0x08AD33ECu   /* (text: x, y, ...) */

#define VT_FIXED     0x08E2CD28u   /* the class left alone */

#define B_BOX      56u
#define B_NAME_PX  140u
#define B_SPEAKER  188u
#define B_AT       216u

#define VERTEX     20u
#define MAX_VERTICES 1024u         /* the game's most: 63 pieces of 3 */

/* Letters outside the screen are left out by the game before we see them, and a text that is small enough
 * for the screen may not have been before: it is written here, then put in its place. */
#define DESK_X 32.0f
#define DESK_Y 64.0f

static float g_scale = 1.0f;
static int g_pct = 100;
static int g_hide_text;
static uint32_t g_text_of, g_draw_of;      /* the bubble whose text is being written, whose frame is being drawn */

static uint32_t arg(int k) { return psp_cpu.r[PSP_REG_A0 + k]; }
static int ours(uint32_t b) { return g_scale != 1.0f && b && psp_read32(b) != VT_FIXED; }
static void times(uint32_t a, float f) { psp_write_f32(a, psp_read_f32(a) * f); }

static void hook_set_text(void (*original)(void)) {
    const uint32_t b = arg(0), text = arg(1);
    original();
    if (ours(b) && text) { times(b + B_BOX, g_scale); times(b + B_BOX + 4, g_scale); }
}

static void hook_text(void (*original)(void)) {
    const uint32_t b = arg(0);
    const int hide = g_hide_text && b && psp_read32(b) != VT_FIXED;
    if (hide) small_text_drop(1);
    if (!ours(b)) { original(); if (hide) small_text_drop(0); return; }
    g_text_of = b;
    original();
    g_text_of = 0;
    if (hide) small_text_drop(0);
    if (psp_cpu.r[PSP_REG_V0]) { times(b + B_BOX, g_scale); times(b + B_BOX + 4, g_scale); }   /* 0: not measured */
}

static void hook_name(void (*original)(void)) {
    const uint32_t b = arg(0);
    const int hide = g_hide_text && b && psp_read32(b) != VT_FIXED;
    if (hide) small_text_drop(1);
    g_text_of = ours(b) ? b : 0;
    original();
    g_text_of = 0;
    if (hide) small_text_drop(0);
}

static void hook_reserve(void (*original)(void)) {
    const uint32_t b = arg(0);
    if (!ours(b)) { original(); return; }
    const float px = psp_read_f32(b + B_NAME_PX);
    psp_write_f32(b + B_NAME_PX, px * g_scale);
    original();
    psp_write_f32(b + B_NAME_PX, px);
}

static void hook_text_push(void (*original)(void)) {
    const uint32_t t = arg(0);
    if (!g_text_of || !t) { original(); return; }
    const float x = psp_read_f32(t), y = psp_read_f32(t + 4);
    const float ox = psp_read_f32(g_text_of + B_AT), oy = psp_read_f32(g_text_of + B_AT + 4);
    psp_write_f32(t, DESK_X);
    psp_write_f32(t + 4, DESK_Y);
    small_text_begin(DESK_X, DESK_Y, scale_map(x, ox, ox, g_scale), scale_map(y, oy, oy, g_scale), g_pct);
    original();
    small_text_end();
    psp_write_f32(t, x);
    psp_write_f32(t + 4, y);
}

static void hook_draw(void (*original)(void)) {
    const uint32_t b = arg(0);
    if (!ours(b)) { original(); return; }
    float box[2], speaker[2];
    for (uint32_t k = 0; k < 2; k++) {
        const float at = psp_read_f32(b + B_AT + 4 * k);
        box[k] = psp_read_f32(b + B_BOX + 4 * k);
        speaker[k] = psp_read_f32(b + B_SPEAKER + 4 * k);
        psp_write_f32(b + B_BOX + 4 * k, box[k] / g_scale);       /* a shout's points are counted from it */
        psp_write_f32(b + B_SPEAKER + 4 * k, scale_map(speaker[k], at, at, 1.0f / g_scale));
    }
    g_draw_of = b;
    original();
    g_draw_of = 0;
    for (uint32_t k = 0; k < 2; k++) {
        psp_write_f32(b + B_BOX + 4 * k, box[k]);
        psp_write_f32(b + B_SPEAKER + 4 * k, speaker[k]);
    }
}

static void hook_vertices(void (*original)(void)) {
    const uint32_t v = arg(1), n = arg(2);
    if (g_draw_of && v && n <= MAX_VERTICES) {
        const float x = psp_read_f32(g_draw_of + B_AT), y = psp_read_f32(g_draw_of + B_AT + 4);
        for (uint32_t a = v; a < v + n * VERTEX; a += VERTEX) {
            psp_write_f32(a, scale_map(psp_read_f32(a), x, x, g_scale));
            psp_write_f32(a + 4, scale_map(psp_read_f32(a + 4), y, y, g_scale));
        }
    }
    original();
}

void bubble_hide_text(int on) { g_hide_text = on; }

void bubble_size_set(int pct) {
    if (pct < BUBBLE_PCT_MIN) pct = BUBBLE_PCT_MIN;
    g_pct = pct >= 100 ? 100 : pct;
    g_scale = (float)g_pct / 100.0f;
}

void bubble_size_init(int pct) {
    bubble_size_set(pct);
    small_text_init();
    psp_hook_set(FN_SET_TEXT, hook_set_text);
    psp_hook_set(FN_TEXT, hook_text);
    psp_hook_set(FN_NAME, hook_name);
    psp_hook_set(FN_NAME_1, hook_name);
    psp_hook_set(FN_RESERVE, hook_reserve);
    psp_hook_set(FN_DRAW_1, hook_draw);
    psp_hook_set(FN_DRAW_2, hook_draw);
    psp_hook_set(FN_DRAW_3, hook_draw);
    psp_hook_set(FN_VERTICES, hook_vertices);
    psp_hook_set(FN_TEXT_PUSH, hook_text_push);
}
