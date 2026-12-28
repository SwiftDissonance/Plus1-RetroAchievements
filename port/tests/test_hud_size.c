/* A smaller HUD (host/hud_size.c), without the game: the hooks run around stand-ins that draw and write as
 * the game's windows do. At every size, everything of the HUD has to be the same picture as at 100%, only
 * smaller and towards its corner; everything else, and everything at 100%, untouched. MIT License. Ours. */
#include "bubble_size.h"
#include "hud_size.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/mem.h"

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)
#define NEAR(a, b, e) (fabsf((a) - (b)) <= (e))

#define WINDOW 0x09000000u
#define VERTS  0x09020000u
#define ICON   0x09030000u
#define ENTRY  0x09050000u
#define MAP    0x09070000u
#define CAMERA 0x09080000u
#define LAYOUT 0x08EE2284u
#define MAP_STATE 0x08ED34D0u

static float f(uint32_t a) { return psp_read_f32(a); }
static void w(uint32_t a, float v) { psp_write_f32(a, v); }

static void call(uint32_t fn, void (*game)(void), uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2; psp_cpu.r[PSP_REG_A3] = a3;
    const psp_hook_fn h = psp_hook_find(fn);
    if (h) h(game); else game();
}

/* what the display list gets */
static float vx[8], vy[8], icon[4], lx, ly, at[4];
static int layout, letters, placed, drawn;
static int sc[4];

static void game_vertices(void) {
    drawn++;
    const uint32_t v = psp_cpu.r[PSP_REG_A1], size = layout == 2 ? 20 : layout == 1 ? 12 : 8;
    for (uint32_t k = 0; k < psp_cpu.r[PSP_REG_A2]; k++) { vx[k] = f(v + k * size); vy[k] = f(v + k * size + 4); }
}
static void game_scissor(void) { for (int k = 0; k < 4; k++) sc[k] = (int)psp_cpu.r[PSP_REG_A0 + k]; }
static void game_icon(void) { drawn++; for (uint32_t k = 0; k < 4; k++) icon[k] = f(psp_cpu.r[PSP_REG_A0] + 4 * k); }
static void game_entry(void) { psp_cpu.r[PSP_REG_V0] = ENTRY; }
static void game_letter(void) {
    lx = (float)(int32_t)psp_cpu.r[PSP_REG_T0] / 64; ly = (float)(int32_t)psp_cpu.r[PSP_REG_T1] / 64;
    call(0x08AD4574u, game_entry, 0, 0, 0, 0);
    letters += psp_cpu.r[PSP_REG_V0] != 0;
}

static void game_text_icon(void) {   /* a text function that puts out a picture */
    w(ICON, 10); w(ICON + 4, 227); w(ICON + 8, 1); w(ICON + 12, 1);
    call(0x08980EA8u, game_icon, ICON, 0, 0, 0);
}

static float bx, by, bw, bh;   /* what a window draws: a box, twice from the same corners, as the game may */
static int scissor_w = 71;
static void game_draw(void) {
    const uint32_t size = layout == 2 ? 20 : layout == 1 ? 12 : 8;
    psp_write32(LAYOUT, (uint32_t)layout);
    for (uint32_t k = 0; k < 4; k++) {
        w(VERTS + k * size, bx + (k & 1 ? bw : 0));
        w(VERTS + k * size + 4, by + (k & 2 ? bh : 0));
        if (layout) psp_write32(VERTS + k * size + 8, 0x11223344u);
    }
    for (int twice = 0; twice < 2; twice++) call(0x08D79F8Cu, game_vertices, 1, VERTS, 4, 0);
    for (uint32_t k = 0; k < 4; k++) {
        CHECK(f(VERTS + k * size) == bx + (k & 1 ? bw : 0) && f(VERTS + k * size + 4) == by + (k & 2 ? bh : 0), "the game's own corners changed");
        CHECK(!layout || psp_read32(VERTS + k * size + 8) == 0x11223344u, "a colour changed");
    }
    w(ICON, bx); w(ICON + 4, by); w(ICON + 8, 1); w(ICON + 12, 1);
    call(0x08980EA8u, game_icon, ICON, 0, 0, 0);
    CHECK(f(ICON) == bx && f(ICON + 8) == 1, "the game's own icon changed");
    call(0x08DAD748u, game_scissor, (uint32_t)(int)bx, (uint32_t)(int)by, (uint32_t)scissor_w, 71);
}
static void game_text(void) {
    psp_cpu.r[PSP_REG_T0] = (uint32_t)(int32_t)(bx * 64); psp_cpu.r[PSP_REG_T1] = (uint32_t)(int32_t)(by * 64);
    call(0x08AD438Cu, game_letter, 0, 0, 0, 0);
}
#define LENS   0x09090000u     /* the map's camera -> +4 the one behind it, whose place on the screen is at +288 */
#define MATRIX 0x090A0000u
static void game_picture_at(void) { for (uint32_t k = 0; k < 4; k++) { at[k] = psp_cpu.f[12 + k]; w(LENS + 288 + 4 * k, at[k]); } }
static void game_move(void) {
    const uint32_t m = psp_cpu.r[PSP_REG_A0];
    for (uint32_t k = 0; k < 16; k++) w(m + 4 * k, k % 5 ? 0.0f : 1.0f);
    w(m + 48, psp_cpu.f[12]); w(m + 52, psp_cpu.f[13]);
}
static void game_lens(void) {
    const uint32_t place = psp_cpu.r[PSP_REG_T0];
    psp_cpu.f[12] = f(place); psp_cpu.f[13] = -f(place + 4);
    call(0x08D7AD18u, game_move, MATRIX, 0, 0, 0);
}
static float lens(uint32_t place) {   /* how large a camera's picture is; both ways alike, and in its place */
    psp_cpu.r[PSP_REG_T0] = place;
    call(0x08AFCF3Cu, game_lens, 0, 0, 0, 0);
    CHECK(f(MATRIX) == f(MATRIX + 20) && f(MATRIX + 40) == 1 && f(MATRIX + 60) == 1 && f(MATRIX + 48) == f(place), "the lens is bent");
    return f(MATRIX);
}
static void game_map_small(void) {   /* 439, 41 of 480x272 */
    psp_cpu.f[12] = 439.0f / 240 - 1; psp_cpu.f[13] = 41.0f / 136 - 1; psp_cpu.f[14] = psp_cpu.f[15] = 1;
    placed++;
    psp_write32(CAMERA + 4, LENS);
    call(0x08AFE060u, game_picture_at, CAMERA, 0, 0, 0);
}
static void nothing(void) { }

static const struct { uint32_t vt, text; float x, y, bx, by, bw, bh; } HUD[] = {   /* where the game has them */
    { 0x08E2BA90u, 0x089BAE40u, 0, 272, 10, 239, 144, 28 }, { 0x08E2A480u, 0x089B0FB4u, 0, 0, 4, 4, 124, 24 },
    { 0x08E29FB0u, 0, 480, 0, 402, 5, 73, 73 }, { 0x08E2A1C0u, 0, 480, 0, 455, 58, 20, 20 }, { 0x08E20F00u, 0, 480, 0, 403, 6, 71, 71 },
    { 0x08E2FFF8u, 0, 480, 272, 337, 173, 149, 94 }, { 0x08E2FD3Cu, 0x089E4248u, 480, 272, 289, 142, 139, 95 },
    { 0x08E2FAFCu, 0x089E2170u, 480, 272, 296, 129, 181, 134 }, { 0x08E302E8u, 0, 480, 272, 406, 204, 46, 46 },
    { 0x08E2C038u, 0, 0, 272, 157, 250, 12, 12 },
    { 0x08E2C330u, 0x089C20B4u, 480, 136, 464, 108, 1, 1 },
    { 0x08E2C958u, 0x089C478Cu, 480, 0, 351, 5, 48, 15 }, { 0x08E2FC60u, 0, 480, 272, 448, 215, 31, 19 }, { 0x08E30240u, 0, 480, 272, 410, 205, 40, 40 },
};
enum { N = sizeof HUD / sizeof HUD[0] };

static void one(uint32_t vt, uint32_t text, float cx, float cy, float s) {
    psp_write32(WINDOW, vt);
    for (layout = 0; layout < 3; layout++) {
        call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
        CHECK(NEAR(vx[0], cx + (bx - cx) * s, 0.01f) && NEAR(vy[0], cy + (by - cy) * s, 0.01f), "%08X at %.2f: %.2f %.2f", vt, s, vx[0], vy[0]);
        CHECK(NEAR(vx[3] - vx[0], bw * s, 0.01f) && NEAR(vy[3] - vy[0], bh * s, 0.01f), "%08X at %.2f: size %.2f %.2f", vt, s, vx[3] - vx[0], vy[3] - vy[0]);
        CHECK(NEAR(icon[0], vx[0], 0.01f) && NEAR(icon[1], vy[0], 0.01f) && NEAR(icon[2], s, 0.001f) && NEAR(icon[3], s, 0.001f), "%08X: its icon", vt);
        CHECK(abs(sc[0] - (int)lroundf(vx[0])) <= 1 && abs(sc[1] - (int)lroundf(vy[0])) <= 1 && abs(sc[2] - (int)lroundf(71 * s)) <= 1 && abs(sc[3] - (int)lroundf(71 * s)) <= 1,
              "%08X at %.2f: scissor %d %d %d %d", vt, s, sc[0], sc[1], sc[2], sc[3]);
    }
    psp_write8(ENTRY + 41, 77);
    if (!text) return;
    call(text, game_text, WINDOW, 0, 0, 0);
    CHECK(NEAR(lx, cx + (bx - cx) * s, 0.02f) && NEAR(ly, cy + (by - cy) * s, 0.02f), "%08X at %.2f: letter %.2f %.2f", vt, s, lx, ly);
}

static void map(float s) {
    call(0x089694D4u, nothing, CAMERA, 0, 0, 0);
    const float x = (at[0] + 1) * 240, y = (at[1] + 1) * 136;   /* the picture's middle, on the screen */
    CHECK(NEAR(x, 480 - 41 * s, 0.01f) && NEAR(y, 41 * s, 0.01f) && NEAR(at[2], s, 0.001f) && NEAR(at[3], s, 0.001f), "the map at %.2f: %.2f %.2f x%.2f", s, x, y, at[2]);
    CHECK(NEAR(lens(LENS + 288), s, 0.001f), "the map is not scaled at %.2f", s);
    w(LENS + 0x1000, 0); w(LENS + 0x1008, 0.5f);          /* another camera: the game's own, whatever it keeps there */
    CHECK(lens(LENS + 0x1000) == 1, "another camera changed");
    const int n = placed;
    call(0x089694D4u, nothing, CAMERA, 0, 0, 0);
    CHECK(placed == n, "the map is placed again every frame");
}

/* The messages at the right edge: every line is written by a call of its own. Which ones get out? */
#define LINE(k) (WINDOW + 136 + (uint32_t)(k) * 116)      /* 0 to 31 scroll, 32 to 63 are numbered */
static int out[64];
static void game_message(void) {
    const int k = (int)((psp_cpu.r[PSP_REG_A0] - LINE(0)) / 116), n = letters;
    game_text();
    out[k] = letters > n;
}
static void game_messages(void) { for (int k = 0; k < 64; k++) call(0x089C2178u, game_message, LINE(k), 0, 0, 0); }
static void message(int k, const uint16_t *t) {
    uint32_t n = 0;
    do psp_write16(LINE(k) + 2 * n, t[n]); while (t[n++]);
}
static void messages(uint64_t hidden, const char *what) {   /* bit k: line k is left out */
    psp_write32(WINDOW, 0x08E2C330u);
    call(0x089C20B4u, game_messages, WINDOW, 0, 0, 0);
    for (int k = 0; k < 64; k++) CHECK(out[k] == !(hidden >> k & 1), "%s: line %d %s", what, k, out[k] ? "written" : "left out");
}
static void multipliers(void) {
    static const uint16_t DROP[] = u"Drop Multiplier", XP[] = u"XP Multiplier", N200[] = u"200%", N500[] = u"500%",
        DROP_C[] = { 0xF703, 0xFF, 0x7524, 'D', 'r', 'o', 'p', ' ', 'M', 'u', 'l', 't', 'i', 'p', 'l', 'i', 'e', 'r', 0 },
        N200_C[] = { 0xF703, 0xFF, 0x7524, '2', '0', '0', '%', 0 }, N300_C[] = { 0xF801, '3', '0', '0', '%', 0 },
        ONE[] = u"Drop Multiplier 200%", DROP_J[] = { 0xF801, 0x30C9, 0x30ED, 0x30C3, 0x30D7, 0x500D, 0x7387, 0 },
        XP_J[] = { 0x7D4C, 0x9A13, 0x5024, 0x500D, 0x7387, 0 }, N300_J[] = { 0xF801, 0xFF13, 0xFF10, 0xFF10, 0xFF05, 0 },
        CITY[] = u"Damage to city: 45%", N45[] = u"45%", MULTI[] = u"Multi", NONE[] = { 0 };
    const uint64_t b = 1;
    for (int k = 0; k < 64; k++) message(k, NONE);
    message(0, DROP); message(1, N200); message(31, XP);   /* those that scroll: chat and what was found */
    message(32, N500);                                     /* the first numbered line has none above it that counts */
    message(34, DROP); message(35, N200); message(36, XP); message(37, N500);
    message(39, DROP_C); message(40, N200_C); message(41, N45);
    message(43, DROP_J); message(44, N300_J); message(46, XP_J); message(47, N300_C);
    message(49, ONE); message(50, CITY); message(51, N45);
    message(53, DROP); message(54, CITY); message(56, MULTI); message(57, N200);
    message(62, XP); message(63, N500);
    const uint64_t hidden = b << 34 | b << 35 | b << 36 | b << 37 | b << 39 | b << 40 | b << 43 | b << 44 | b << 46 | b << 47 | b << 49 | b << 53 | b << 62 | b << 63;
    for (int pct = 100; pct >= 50; pct -= 25) {
        hud_size_set(pct);
        messages(0, "on");
        hud_multipliers_set(0);
        messages(hidden, "off");
        CHECK(NEAR(lx, 480 - (480 - bx) * (float)pct / 100, 0.02f), "a line beside a hidden one at %d %%", pct);
        hud_hide_set(1);                                      /* HIDE HUD hides them all, also behind a hidden multiplier */
        messages(~(uint64_t)0, "off, HIDE HUD");
        hud_multipliers_set(1);
        messages(~(uint64_t)0, "on, HIDE HUD");
        hud_hide_set(0);
        messages(0, "on again");
        psp_write32(WINDOW, 0x08E2D7E8u);                     /* another window's text is never read as messages */
        hud_multipliers_set(0);
        const int n = letters;
        call(0x089C20B4u, game_messages, WINDOW, 0, 0, 0);
        CHECK(letters == n + 64, "another window lost lines");
        hud_multipliers_set(1);
    }
    hud_size_set(100);
}

static void box(float x, float y, float bw_, float bh_) { bx = x; by = y; bw = bw_; bh = bh_; }

int main(void) {
    psp_mem_init();
    psp_register(0x089693F4u, nothing);
    bubble_size_init(100);
    hud_size_init(100);
    psp_write32(MAP_STATE, MAP);
    {   /* the game places the minimap once, when it starts */
        call(0x089693F4u, game_map_small, CAMERA, 0, 0, 0);
        CHECK(NEAR(at[0], 439.0f / 240 - 1, 1e-6f) && at[2] == 1, "the map at 100%%");
    }
    for (int pct = 100; pct >= HUD_PCT_MIN; pct -= 5) {
        const float s = (float)pct / 100;
        hud_size_set(pct);
        for (int k = 0; k < N; k++) {
            box(HUD[k].bx, HUD[k].by, HUD[k].bw, HUD[k].bh);
            one(HUD[k].vt, HUD[k].text, HUD[k].x, HUD[k].y, s);
            CHECK(HUD[k].text == 0 || psp_read8(ENTRY + 41) == (pct == 100 ? psp_read8(ENTRY + 41) : pct), "a letter's own size");
        }
        box(0, 0, 480, 272);                                  /* the glow at low HP fills the screen at every size */
        one(0x08E2B160u, 0, 0, 0, 1);
        psp_write32(WINDOW, 0x08E2B160u);
        call(0x089B9324u, game_text_icon, WINDOW, 0, 0, 0);
        CHECK(NEAR(icon[0], 10 * s, 0.01f) && NEAR(icon[1], 272 - 45 * s, 0.01f) && NEAR(icon[2], s, 0.001f), "the player's picture at %.2f: %.2f %.2f", s, icon[0], icon[1]);
        {   /* the status pictures keep their place beside the HP window */
            box(10, 239, 144, 28); one(0x08E2BA90u, 0, 0, 272, s);
            const float right = vx[3];
            box(157, 250, 12, 12); one(0x08E2C038u, 0, 0, 272, s);
            CHECK(NEAR(vx[0] - right, 3 * s, 0.01f), "status pictures at %.2f: %.2f from the HP window", s, vx[0] - right);
        }
        for (uint32_t style = 0; style < 13; style++) {       /* the timers, told from notices by their style */
            psp_write32(WINDOW + 156, style);
            if (style == 11) box(380, 228, 96, 20);
            else box(380, 80, 96, 20);
            one(0x08E2D240u, 0x089CE544u, 480, style == 11 ? 272 : 0, style == 2 || style == 11 ? s : 1);
            if (style != 2) continue;
            CHECK(vy[0] >= 78 * s && vy[3] <= 136 - 28 * s, "the timer at %.2f runs into the minimap or the messages: %.1f to %.1f", s, vy[0], vy[3]);
        }
        call(0x089693F4u, game_map_small, CAMERA, 0, 0, 0);
        map(s);
        box(300, 100, 50, 20);                                /* what is not the HUD: a menu, damage numbers, a menu with the palette's text function */
        one(0x08E2A8D0u, 0, 0, 0, 1);
        one(0x08E2D7E8u, 0x089E2170u, 0, 0, 1);
        CHECK(pct == 100 || psp_read8(ENTRY + 41) == 0, "another text's letters are marked small");
        call(0x08D79F8Cu, game_vertices, 1, VERTS, 4, 0);
        CHECK(vx[0] == 300, "drawing outside of every window changed");
        layout = 2;
        scissor_w = 480;                                      /* the whole screen stays the whole screen */
        psp_write32(WINDOW, 0x08E20F00u);
        box(0, 0, 480, 272);
        call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
        CHECK(sc[0] == 0 && sc[2] == 480, "the full scissor changed");
        scissor_w = 71;
        layout = 1;                                           /* the square under the map: small only for the minimap */
        box(375, -23, 128, 128);
        psp_write32(MAP + 136, 0);
        call(0x08969BE8u, game_draw, 0, 0, 0, 0);
        CHECK(NEAR(vx[0], 480 - 105 * s, 0.01f) && NEAR(vy[0], -23 * s, 0.01f), "under the minimap at %.2f: %.2f", s, vx[0]);
        psp_write32(MAP + 136, 4);
        call(0x08969BE8u, game_draw, 0, 0, 0, 0);
        CHECK(vx[0] == 375, "under the large map at %.2f: %.2f", s, vx[0]);
    }
    hud_size_set(20);                                         /* no smaller than the smallest */
    box(10, 239, 144, 28);
    one(0x08E2BA90u, 0x089BAE40u, 0, 272, 0.5f);

    /* HIDE HUD: nothing of the HUD, the bubbles and the world's own texts gets out, at any size; the rest does */
    static const uint32_t WORLD[] = { 0x08E2CC58u, 0x08E2CA58u, 0x08E2CB78u, 0x08E2A5E8u, 0x08E2A8D0u, 0x08E2AB90u, 0x08E4E370u };
    for (int pct = 100; pct >= 50; pct -= 25) {
        hud_size_set(pct);
        hud_hide_set(1);
        box(10, 239, 144, 28);
        drawn = letters = 0;
        layout = 2;
        psp_write32(WINDOW, 0x08E2B160u);
        call(0x089B9324u, game_text_icon, WINDOW, 0, 0, 0);
        for (int k = 0; k < N + 7; k++) {
            psp_write32(WINDOW, k < N ? HUD[k].vt : WORLD[k - N]);
            call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
            CHECK(sc[0] >= 480, "the map is still seen");
            if (k < N && HUD[k].text) call(HUD[k].text, game_text, WINDOW, 0, 0, 0);
        }
        psp_write32(WINDOW, 0x08E2D240u);                     /* the timers */
        for (uint32_t style = 2; style <= 11; style += 9) {
            psp_write32(WINDOW + 156, style);
            call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
            call(0x089CE544u, game_text, WINDOW, 0, 0, 0);
        }
        call(0x08A60B54u, game_text, 0, 0, 0, 0);
        psp_write32(MAP + 136, 0);
        call(0x08969BE8u, game_draw, 0, 0, 0, 0);
        psp_write32(WINDOW, 0x08E2CC58u);                     /* a speech bubble's text and name */
        call(0x089CBC78u, game_text, WINDOW, 0, 0, 0);
        call(0x089CBDB0u, game_text, WINDOW, 0, 0, 0);
        CHECK(drawn == 0 && letters == 0, "hidden at %d %%: %d drawn, %d letters", pct, drawn, letters);
        psp_write32(WINDOW, 0x08E2D7E8u);                     /* a menu */
        call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
        call(0x089E2170u, game_text, WINDOW, 0, 0, 0);
        psp_write32(MAP + 136, 4);                            /* the large map */
        call(0x08969BE8u, game_draw, 0, 0, 0, 0);
        psp_write32(WINDOW, 0x08E2D240u);                     /* a notice */
        psp_write32(WINDOW + 156, 4);
        call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
        call(0x089CE544u, game_text, WINDOW, 0, 0, 0);
        CHECK(drawn == 9 && letters == 2 && vx[0] == 10 && sc[0] == 10, "hidden: a menu draws %d, %d letters", drawn, letters);
        hud_hide_set(0);
        box(10, 239, 144, 28);
        one(0x08E2BA90u, 0x089BAE40u, 0, 272, (float)pct / 100);
        CHECK(drawn > 6, "shown again");
    }
    for (int pct = 100; pct >= 50; pct -= 25) {               /* TIMER off: only the timers go */
        hud_size_set(pct);
        layout = 2;
        box(380, 80, 96, 20);
        for (int on = 0; on < 2; on++) {
            hud_timer_set(on);
            for (uint32_t style = 0; style < 13; style++) {
                psp_write32(WINDOW, 0x08E2D240u);
                psp_write32(WINDOW + 156, style);
                drawn = letters = 0;
                call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
                call(0x089CE544u, game_text, WINDOW, 0, 0, 0);
                const int gone = !on && (style == 2 || style == 11);
                CHECK(gone ? !drawn && !letters : drawn == 3 && letters == 1, "timer %d, style %u at %d %%: %d drawn, %d letters", on, style, pct, drawn, letters);
            }
            psp_write32(WINDOW, 0x08E2BA90u);
            drawn = 0;
            call(0x089F7DA0u, game_draw, WINDOW, 0, 0, 0);
            CHECK(drawn == 3, "the HP window goes with the timer");
        }
    }
    box(464, 108, 1, 1);
    multipliers();
    for (int pct = 100; pct >= HUD_PCT_MIN; pct -= 5) {       /* the multipliers stay below the minimap and above the palette's help */
        const float s = (float)pct / 100, top = 136 - 28 * s, bottom = 136 - 4 * s;
        CHECK(top >= 78 * s && bottom <= 272 - 130 * s, "the multipliers at %d %%: %.1f to %.1f", pct, top, bottom);
    }
    printf("test_hud_size: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
