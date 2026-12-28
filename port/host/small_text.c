/* Text drawn smaller than the game's, for the speech bubbles and the HUD. MIT License. Ours.
 *
 * The game puts the letters of a text on a list while it moves its windows, and draws the list later.
 * So a letter is scaled twice: its place as it is put on the list (in 1/64 pixel, so the lines keep their
 * shape), and the letter itself when its corners are handed to the display list (its size on the list is in
 * whole pixels, and the game adds a fixed edge of a pixel to it). How small it is stays with it on the list. */
#include "small_text.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <math.h>

#define FN_LETTER    0x08AD438Cu   /* (list, letter, group, picture, x * 64, y * 64, width, size) */
#define FN_ENTRY     0x08AD4574u   /* -> a free entry of that list, or 0 */
#define FN_LETTERS   0x08AD3B98u   /* (letters): draws the list */
#define FN_SPRITES   0x08D94330u   /* (6 = sprites, 415, corners, 0, corners of 24 bytes: u, v, colour, x, y, z) */
#define FN_ICON      0x08980EA8u   /* (icon: x, y, scale x, scale y): copies it to a list of its own */

/* the letters and an entry of their list */
#define L_FIRST    160u
#define L_PICTURES 200u            /* 12 bytes each: the letter it shows now */
#define E_NEXT     0u
#define E_X        4u              /* and y: 1/64 pixel */
#define E_PICTURE  14u
#define E_LETTER   18u
#define E_TWICE    40u             /* drawn twice, with a shadow */
#define E_PCT      41u             /* ours: 41 to 43 are padding in the game; 0 = the game's size */
#define CORNER     24u

static struct { float from_x, from_y, to_x, to_y, scale; int pct; } g_t;   /* pct 0: not between begin and end */
static int g_drop;
static int g_used;                         /* some text has been small: the lists may hold marked entries */
static uint32_t g_letters, g_entry;        /* while the letters are drawn: which, and the next entry */

float scale_map(float p, float from, float to, float scale) { return to + (p - from) * scale; }

static uint32_t arg(int k) { return psp_cpu.r[PSP_REG_A0 + k]; }

void small_text_begin(float from_x, float from_y, float to_x, float to_y, int pct) {
    g_t.from_x = from_x; g_t.from_y = from_y; g_t.to_x = to_x; g_t.to_y = to_y;
    g_t.scale = (float)pct / 100.0f;
    g_t.pct = pct;
    g_used = 1;
}
void small_text_end(void) { g_t.pct = 0; }
void small_text_drop(int on) { g_drop = on; }

static void hook_letter(void (*original)(void)) {
    if (g_t.pct) {
        uint32_t *r = psp_cpu.r;
        r[PSP_REG_T0] = (uint32_t)(int32_t)lroundf(scale_map((float)(int32_t)r[PSP_REG_T0], g_t.from_x * 64, g_t.to_x * 64, g_t.scale));
        r[PSP_REG_T1] = (uint32_t)(int32_t)lroundf(scale_map((float)(int32_t)r[PSP_REG_T1], g_t.from_y * 64, g_t.to_y * 64, g_t.scale));
    }
    original();
}

static void hook_entry(void (*original)(void)) {
    if (g_drop) { psp_cpu.r[PSP_REG_V0] = 0; return; }   /* as when the list is full: the game leaves the letter out */
    original();
    if (g_used && psp_cpu.r[PSP_REG_V0]) psp_write8(psp_cpu.r[PSP_REG_V0] + E_PCT, (uint8_t)g_t.pct);
}

static void hook_letters(void (*original)(void)) {
    if (g_used) { g_letters = arg(0); g_entry = psp_read32(g_letters + L_FIRST); }
    original();
    g_letters = 0;
}

/* The corners come in the order of the list: two for an entry, four for one drawn twice, none for one
 * whose picture shows another letter by now. */
static void hook_sprites(void (*original)(void)) {
    if (g_letters && arg(0) == 6 && arg(1) == 415) {
        uint32_t v = psp_cpu.r[PSP_REG_T0];
        const uint32_t end = v + arg(2) * CORNER;
        while (v < end && g_entry) {
            const uint32_t e = g_entry;
            g_entry = psp_read32(e + E_NEXT);
            if (psp_read16(g_letters + L_PICTURES + 12u * psp_read16(e + E_PICTURE)) != psp_read16(e + E_LETTER)) continue;
            const uint32_t next = v + (psp_read8(e + E_TWICE) ? 4u : 2u) * CORNER;
            const float scale = (float)psp_read8(e + E_PCT) / 100.0f;
            if (scale > 0.0f) {
                const float x = (float)(int16_t)psp_read16(e + E_X) / 64, y = (float)(int16_t)psp_read16(e + E_X + 2) / 64;
                for (uint32_t a = v; a < next && a < end; a += CORNER) {
                    psp_write_f32(a + 12, scale_map(psp_read_f32(a + 12), x, x, scale));
                    psp_write_f32(a + 16, scale_map(psp_read_f32(a + 16), y, y, scale));
                }
            }
            v = next;
        }
    }
    original();
}

static void hook_icon(void (*original)(void)) {
    const uint32_t i = arg(0);
    if (g_drop) { psp_cpu.r[PSP_REG_V0] = 1; return; }   /* 1: it is on the list */
    if (!g_t.pct || !i) { original(); return; }
    float was[4];
    for (uint32_t k = 0; k < 4; k++) was[k] = psp_read_f32(i + 4 * k);
    psp_write_f32(i, scale_map(was[0], g_t.from_x, g_t.to_x, g_t.scale));
    psp_write_f32(i + 4, scale_map(was[1], g_t.from_y, g_t.to_y, g_t.scale));
    psp_write_f32(i + 8, was[2] * g_t.scale);
    psp_write_f32(i + 12, was[3] * g_t.scale);
    original();
    for (uint32_t k = 0; k < 4; k++) psp_write_f32(i + 4 * k, was[k]);
}

void small_text_init(void) {
    psp_hook_set(FN_LETTER, hook_letter);
    psp_hook_set(FN_ICON, hook_icon);
    psp_hook_set(FN_ENTRY, hook_entry);
    psp_hook_set(FN_LETTERS, hook_letters);
    psp_hook_set(FN_SPRITES, hook_sprites);
}
