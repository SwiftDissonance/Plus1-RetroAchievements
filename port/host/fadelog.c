/* A dev aid (fade-60fps, 2026-12-23). Not in prod builds. MIT License. Ours.
 *
 * PSP2I_FADE_LOG=1 writes to the game log, only when something changes:
 *  - every start and end of a fade, with the game code that asked for it;
 *  - the fade manager, the fader, the effect fader and the mission's state machine;
 *  - which code draws a full-screen untextured quad, and its colour;
 *  - speech bubbles: each state change, and each time one shows without its text.
 * When the screen stays black for 4 s, the game's RAM is saved (logs\fade_ram_N.ram, at most 6):
 * that is the game's memory, never commit it. */
#include "fadelog.h"
#include "gamelog.h"
#include "logfile.h"
#include "extram.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FN_FADE_BEGIN   0x0893A720u   /* frames, delay, alpha, hold */
#define FN_FADE_END     0x0893A768u
#define FN_QUAD         0x08D79F8Cu   /* 1 = strip, vertices (x, y, colour), count */
#define FN_BUBBLE_STEP  0x089CAA00u
#define FN_BUBBLE_MAKE  0x089CA324u
#define FN_TEXT_PUSH    0x08AD33ECu
#define FN_LETTER_PICTURE 0x08AD2DDCu
#define FN_LETTER_ENTRY   0x08AD4574u
#define FADE_MANAGER    0x08ED28B8u
#define FADE_LIMIT_ON   0x08ED28B4u
#define FADER           0x08ED2E54u
#define EFFECT_FADER    0x08EDEF6Cu
#define MISSION         0x08ED2958u
/* Two that are under the picture, not over it (seen on every frame of the start-up movie). */
#define RA_CLEAR        0x089EFA14u
#define RA_MOVIE        0x08D3EDB4u
#define RAM_LO          0x08800000u
#define RAM_LEN         0x01800000u

static int g_on, g_dumps;
static psp_hook_fn g_next_quad, g_next_push, g_next_entry;   /* bubble_size.c's, which was there first */
static char g_dir[700];
static uint32_t g_quad_ra, g_quad_colour, g_quad_seen;
static struct { uint32_t ra, first, last; uint64_t from, at; } g_quads[24];   /* who draws one, and when last */
static int g_black, g_quad_lines;

static int data(uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u && !(a & 3); }
static uint32_t r32(uint32_t a) { return data(a) ? psp_read32(a) : 0; }
static unsigned long long vb(void) { return (unsigned long long)psp_sched_vblank_count(); }

/* The return addresses still on the game's stack: words right after a call instruction. */
static const char *callers(void) {
    static char s[200];
    int n = snprintf(s, sizeof s, "%08X", psp_cpu.r[PSP_REG_RA]), k = 0;
    for (uint32_t a = psp_cpu.r[PSP_REG_SP], e = a + 0x600; data(a) && a < e && k < 10; a += 4) {
        const uint32_t w = psp_read32(a);
        if (w < 0x08804008u || w >= 0x08E00000u || (w & 3)) continue;
        const uint32_t op = psp_read32(w - 8);
        if ((op >> 26) != 3 && !((op >> 26) == 0 && (op & 63) == 9)) continue;
        n += snprintf(s + n, sizeof s - (size_t)n, " %08X", w);
        k++;
    }
    return s;
}

static void hook_begin(void (*original)(void)) {
    const uint32_t *r = psp_cpu.r;
    gamelog_note("[fade] vb %llu BEGIN frames %d delay %d alpha %d hold %d from %s", vb(), (int)r[4], (int)r[5], (int)r[6],
                 (int)r[7], callers());
    original();
}

static void hook_end(void (*original)(void)) {
    const uint32_t m = r32(FADE_MANAGER);
    const uint32_t *r = psp_cpu.r;
    gamelog_note("[fade] vb %llu END frames %d delay %d alpha %d (manager active %d) from %s", vb(), (int)r[4], (int)r[5],
                 (int)r[6], m ? psp_read8(m + 32) : -1, callers());
    original();
}

static void hook_quad(void (*original)(void)) {
    const uint32_t kind = psp_cpu.r[4], v = psp_cpu.r[5], n = psp_cpu.r[6];
    if (kind == 1 && n == 4 && data(v) && psp_read_f32(v) == 0.0f && psp_read_f32(v + 4) == 0.0f
        && psp_read_f32(v + 36) >= 480.0f && psp_read_f32(v + 40) >= 272.0f && (psp_read32(v + 8) & 0xFF)) {
        const uint32_t ra = psp_cpu.r[PSP_REG_RA];
        int k = 0;
        while (k < 23 && g_quads[k].ra && g_quads[k].ra != ra) k++;
        if ((g_quads[k].ra != ra || vb() - g_quads[k].at > 30) && g_quad_lines < 2000) {
            g_quad_lines++;
            gamelog_note("[fade] vb %llu full-screen quad, colour %08X, drawn from %s", vb(), psp_read32(v + 8), callers());
            g_quads[k].first = psp_read32(v + 8);
            g_quads[k].from = vb();
        }
        g_quads[k].ra = ra;
        g_quads[k].at = vb();
        g_quads[k].last = psp_read32(v + 8);
        if (ra != RA_CLEAR && ra != RA_MOVIE) {
            g_quad_ra = ra;
            g_quad_colour = psp_read32(v + 8);
            g_quad_seen = 1;
        }
    }
    if (g_next_quad) g_next_quad(original);
    else original();
}

typedef struct { uint32_t obj, text, step, born; uint8_t state; int blank; } bubble;
static bubble g_bub[32];
static int g_text_pushed;

static void hook_text_push(void (*original)(void)) {
    g_text_pushed++;
    if (g_next_push) g_next_push(original);
    else original();
}

static void hook_bubble_make(void (*original)(void)) {   /* who speaks in one: its style and the code that asked */
    const uint32_t b = psp_cpu.r[4], style = psp_cpu.r[8];
    gamelog_note("[bubble] vb %llu %08X made, style %d, from %s", vb(), b, (int)style, callers());
    original();
}

/* The two places where the game leaves a letter out without a word: no free cell in its 300 letter pictures,
 * no free entry in its list of letters. */
static void letter_lost(const char *what) {
    static uint64_t last;
    static unsigned n;
    n++;
    if (last && vb() - last < 30) return;
    last = vb();
    gamelog_note("[bubble] vb %llu letters left out: %s (%u so far), from %s", vb(), what, n, callers());
}
static void hook_letter_picture(void (*original)(void)) { original(); if (psp_cpu.r[2] == 0xFFFFFFFFu) letter_lost("no free letter picture"); }
static void hook_letter_entry(void (*original)(void)) { if (g_next_entry) g_next_entry(original); else original(); if (!psp_cpu.r[2]) letter_lost("no free letter entry"); }

static void hook_bubble(void (*original)(void)) {
    const uint32_t b = psp_cpu.r[4];
    g_text_pushed = 0;
    original();
    if (!data(b)) return;
    bubble *p = NULL, *old = &g_bub[0];
    for (int i = 0; i < 32; i++) {
        if (g_bub[i].obj == b && vb() - g_bub[i].step < 30) { p = &g_bub[i]; break; }
        if (g_bub[i].step < old->step) old = &g_bub[i];
    }
    const uint8_t state = psp_read8(b + 33);
    const uint32_t text = r32(b + 164);
    if (!p) {
        p = old;
        memset(p, 0, sizeof *p);
        p->obj = b; p->born = (uint32_t)vb(); p->state = 0xFF;
    }
    p->step = (uint32_t)vb();
    const float size = psp_read_f32(b + 96);
    const int shown = !(psp_read32(b + 144) & 8) && size > 0.2f;
    const int blank = shown && !g_text_pushed;
    if (p->state != state || p->text != text)
        gamelog_note("[bubble] vb %llu %08X style %d state %d->%d clock %d (in %.2f stay %.2f out %.2f) size %.2f text %08X first %04X next %08X glyphs %X/%X",
                     vb(), b, (int)r32(b + 132), p->state == 0xFF ? -1 : p->state, state, (int)r32(b + 88), psp_read_f32(b + 68),
                     psp_read_f32(b + 72), psp_read_f32(b + 76), size, text, data(text) ? psp_read16(text) : 0, r32(b + 168),
                     r32(b + 172), r32(b + 176));
    if (blank) p->blank++;
    if (blank && p->blank == 12)
        gamelog_note("[bubble] vb %llu %08X BLANK for 12 frames: state %d clock %d size %.2f flags %X text %08X from %s", vb(), b,
                     state, (int)r32(b + 88), size, r32(b + 144), text, callers());
    if (!blank) {
        if (p->blank >= 12) gamelog_note("[bubble] vb %llu %08X blank ended after %d frames", vb(), b, p->blank);
        p->blank = 0;
    }
    p->state = state;
    p->text = text;
}

static void save_ram(void) {
    char name[64], path[800];
    snprintf(name, sizeof name, "fade_ram_%d.ram", ++g_dumps);
    log_path(path, sizeof path, g_dir, name);
    const void *p = psp_mem_ptr(RAM_LO, RAM_LEN);
    FILE *f = p ? fopen(path, "wb") : NULL;
    if (f) { fwrite(p, 1, RAM_LEN, f); fclose(f); }
    gamelog_note("[fade] vb %llu black for 4 s: RAM -> %s", vb(), f ? path : "(not saved)");
}

void fadelog_vblank(void) {
    if (!g_on) return;
    static uint64_t last;
    if (vb() == last) return;
    last = vb();
    for (int k = 0; k < 24; k++)   /* a fade that is through: from which colour to which, and how long it took */
        if (g_quads[k].from && vb() - g_quads[k].at == 5) {
            gamelog_note("[fade] vb %llu quad of %08X gone: colour %08X to %08X in %llu vblanks", vb(), g_quads[k].ra, g_quads[k].first,
                         g_quads[k].last, (unsigned long long)(g_quads[k].at - g_quads[k].from));
            g_quads[k].from = 0;
        }
    static char was[3][200];
    char now[3][200] = { "", "", "" };
    const uint32_t m = r32(FADE_MANAGER), f = r32(FADER), e = r32(EFFECT_FADER), s = r32(MISSION);
    /* The counters (+36, +40, alpha) move every frame: they are printed, but do not count as a change. */
    if (m && f)
        snprintf(now[0], sizeof now[0], "manager active %d hold %d target %d waiting %d limit %d | fader full %d none %d step %.4f",
                 psp_read8(m + 32), psp_read8(m + 33), (int)r32(m + 44), (int)r32(m + 40) > 0, psp_read8(FADE_LIMIT_ON),
                 r32(f + 36) == 255, r32(f + 36) == 0, psp_read_f32(f + 44));
    if (e)
        snprintf(now[1], sizeof now[1], "effect fader: on %d full %d none %d colour %08X", psp_read8(e + 72), r32(e + 76) == 255,
                 r32(e + 76) == 0, r32(e + 80));
    if (s)
        snprintf(now[2], sizeof now[2], "mission %08X: state %d was %d sub %d next %d a %d b %d c %d d %d e %d results %X f %d g %d", s,
                 (int)r32(s + 500), (int)r32(s + 504), (int)r32(s + 6844), (int)r32(s + 6804), psp_read8(s + 6808),
                 psp_read8(s + 6809), psp_read8(s + 6810), psp_read8(s + 6811), psp_read8(s + 508), r32(s + 512),
                 psp_read8(s + 509), psp_read8(s + 511));
    for (int i = 0; i < 3; i++)
        if (strcmp(now[i], was[i])) {
            strcpy(was[i], now[i]);
            if (i == 0 && m && f)
                gamelog_note("[fade] vb %llu %s | frames %d wait %d alpha %d", vb(), now[i], (int)r32(m + 36), (int)r32(m + 40), (int)r32(f + 36));
            else gamelog_note("[fade] vb %llu %s", vb(), now[i][0] ? now[i] : "(gone)");
            if (i == 2 && s) gamelog_note("[fade]   mission countdown %d", (int)r32(s + 852));
        }
    if (g_quad_seen && (g_quad_colour & 0xFF) == 0xFF) {
        if (++g_black == 4 * 60 && g_dumps < 6) save_ram();
        if (g_black % 300 == 0)
            gamelog_note("[fade] vb %llu black for %d vblanks, drawn from %08X; manager frames %d wait %d", vb(), g_black, g_quad_ra,
                         m ? (int)r32(m + 36) : -1, m ? (int)r32(m + 40) : -1);
    } else {
        if (g_black > 60) gamelog_note("[fade] vb %llu no longer black (%d vblanks)", vb(), g_black);
        g_black = 0;
    }
    /* At 30 fps the game draws on every other vblank: keep a quad for two of them. */
    if (g_quad_seen && ++g_quad_seen > 3) g_quad_seen = 0;
}

/* PSP2I_TEST_BUBBLES=1: speech bubbles without a fight, to look at their size. Where the game has bubbles (in a
 * lobby or a mission) the player says something every few seconds, in each of the three styles in turn, and
 * two places next to the player speak too. The game's own functions make them. */
#define FN_BUBBLES_STEP 0x089C8FFCu   /* the list of bubbles, every frame */
#define FN_SAY          0x089C9B88u   /* (character's id, text, style) */
#define FN_SAY_AT       0x089C9CE8u   /* (place, text, style) */
#define PLAYER          0x08ED52F8u   /* -> +304 the place, +772 the id */

static void hook_test_bubbles(void (*original)(void)) {
    static const char *const SAY[3] = { "This is a speech bubble with\ntwo lines of text in it.", "Watch out!\nIt's right behind you!", "Hmm... was that a rare drop?" };
    static uint32_t mem;
    static uint64_t next;
    static int turn;
    original();
    const uint32_t p = r32(PLAYER);
    if (!data(p) || vb() < next) return;
    if (!mem) {
        mem = extram_alloc(1024);
        for (uint32_t k = 0; mem && k < 3; k++)
            for (uint32_t i = 0; i <= strlen(SAY[k]); i++) psp_write16(mem + 256 * k + 2 * i, (uint8_t)SAY[k][i]);
    }
    if (!mem) return;
    next = vb() + 420;
    const uint32_t k = (uint32_t)turn++ % 3, a = (k + 1) % 3, b = (k + 2) % 3;
    psp_call_guest(FN_SAY, p + 772, mem + 256 * k, k + 1);
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t at = mem + 768 + 16 * side;
        psp_write_f32(at, psp_read_f32(p + 304) + (side ? 25.0f : -25.0f));
        psp_write_f32(at + 4, psp_read_f32(p + 308) + 15.0f);
        psp_write_f32(at + 8, psp_read_f32(p + 312));
        psp_call_guest(FN_SAY_AT, at, mem + 256 * (side ? a : b), (side ? a : b) + 1);
    }
    gamelog_note("[bubble] vb %llu test bubbles, the player's in style %u", vb(), k + 1);
}

void fadelog_init(const char *dir) {
    const char *t = getenv("PSP2I_TEST_BUBBLES");
    if (t && *t == '1') psp_hook_set(FN_BUBBLES_STEP, hook_test_bubbles);
    const char *e = getenv("PSP2I_FADE_LOG");
    if (!e || *e != '1') return;
    g_on = 1;
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    psp_hook_set(FN_FADE_BEGIN, hook_begin);
    psp_hook_set(FN_FADE_END, hook_end);
    g_next_quad = psp_hook_find(FN_QUAD);
    g_next_push = psp_hook_find(FN_TEXT_PUSH);
    g_next_entry = psp_hook_find(FN_LETTER_ENTRY);
    psp_hook_set(FN_QUAD, hook_quad);
    psp_hook_set(FN_BUBBLE_MAKE, hook_bubble_make);
    psp_hook_set(FN_BUBBLE_STEP, hook_bubble);
    psp_hook_set(FN_TEXT_PUSH, hook_text_push);
    psp_hook_set(FN_LETTER_PICTURE, hook_letter_picture);
    psp_hook_set(FN_LETTER_ENTRY, hook_letter_entry);
    gamelog_note("[fade] log on (PSP2I_FADE_LOG)");
}
