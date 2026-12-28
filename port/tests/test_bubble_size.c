/* Smaller speech bubbles (host/bubble_size.c), without the game: the hooks run around stand-ins that use a
 * bubble's fields as the game's functions do. At every size, everything has to be the same picture as at
 * 100%, only smaller: text, name, icon, frame and tail; and nothing of the object may stay changed but the
 * place it takes. MIT License. Ours. */
#include "bubble_size.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/mem.h"

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)
#define NEAR(a, b, e) (fabsf((a) - (b)) <= (e))

#define BUBBLE 0x09000000u
#define TEXT   0x09010000u
#define VERTS  0x09020000u
#define ICON   0x09030000u
#define LETTERS 0x09040000u   /* the letters: +160 the first entry, +200 what the pictures show */
#define ENTRIES 0x09050000u   /* 44 bytes each */
#define CORNERS 0x09060000u
#define SPEECH 0x08E2CC58u
#define FIXED  0x08E2CD28u

static float f(uint32_t a) { return psp_read_f32(a); }
static void w(uint32_t a, float v) { psp_write_f32(a, v); }

static void call(uint32_t fn, void (*game)(void), uint32_t a0, uint32_t a1, uint32_t a2) {
    psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2;
    const psp_hook_fn h = psp_hook_find(fn);
    if (h) h(game); else game();
}

/* what came out: letters (x, y in pixels, size), corners */
static float lx[64], ly[64], vx[64], vy[64], icon[4];
static int nl, nv, lost;
static float cw[64][3];   /* a letter's corners: left, right, bottom */

static int stale = -1;   /* this letter's picture shows another one by now: not drawn */
static void game_sprites(void) { }
static void game_letters(void) {   /* the list's corners, in two parts */
    uint32_t v = CORNERS, from = CORNERS;
    int k = 0;
    for (uint32_t e = psp_read32(LETTERS + 160); e; e = psp_read32(e), k++) {
        if (psp_read16(LETTERS + 200 + 12u * psp_read16(e + 14)) != psp_read16(e + 18)) continue;
        const float x = (float)(int16_t)psp_read16(e + 4) / 64, y = (float)(int16_t)psp_read16(e + 6) / 64;
        for (int twice = psp_read8(e + 40); twice >= 0; twice--) {   /* an edge of one pixel around 10 x 10 */
            w(v + 12, x - 1); w(v + 16, y - 1); w(v + 36, x + 11); w(v + 40, y + 11);
            v += 48;
        }
        if (k == 6) { psp_cpu.r[PSP_REG_T0] = from; call(0x08D94330u, game_sprites, 6, 415, (v - from) / 24); from = v; }
    }
    psp_cpu.r[PSP_REG_T0] = from;
    call(0x08D94330u, game_sprites, 6, 415, (v - from) / 24);
    k = 0; v = CORNERS;
    for (uint32_t e = psp_read32(LETTERS + 160); e; e = psp_read32(e), k++) {
        if (k == stale) continue;
        for (int twice = psp_read8(e + 40); twice >= 0; twice--, v += 48) { cw[k][0] = f(v + 12); cw[k][1] = f(v + 36); cw[k][2] = f(v + 40); }
    }
}
static void game_entry(void) { psp_cpu.r[PSP_REG_V0] = ENTRIES + 44 * (uint32_t)nl; }
static void game_letter(void) {
    lx[nl] = (float)(int32_t)psp_cpu.r[PSP_REG_T0] / 64; ly[nl] = (float)(int32_t)psp_cpu.r[PSP_REG_T1] / 64;
    const uint32_t x = psp_cpu.r[PSP_REG_T0], y = psp_cpu.r[PSP_REG_T1];
    CHECK(psp_cpu.r[PSP_REG_T3] == 10, "a letter's size on the list changed");
    call(0x08AD4574u, game_entry, 0, 0, 0);
    const uint32_t e = psp_cpu.r[PSP_REG_V0], n = (uint32_t)nl++;
    psp_write32(e, 0);
    psp_write32(n ? e - 44 : LETTERS + 160, e);
    psp_write16(e + 4, (uint16_t)x); psp_write16(e + 6, (uint16_t)y);
    psp_write16(e + 14, (uint16_t)n); psp_write16(e + 18, (uint16_t)(65 + n));
    psp_write8(e + 40, n % 3 == 1);
    psp_write16(LETTERS + 200 + 12 * n, (uint16_t)(65 + n + ((int)n == stale)));
}
static void game_icon(void) { for (uint32_t k = 0; k < 4; k++) icon[k] = f(psp_cpu.r[PSP_REG_A0] + 4 * k); }
static void game_push(void) {   /* two lines of 10 letters 12 wide; one outside the screen is left out */
    const float x = f(TEXT), y = f(TEXT + 4);
    for (int i = 0; i < 20; i++) {
        const float px = x + (float)(i % 10) * 12, py = y + (float)(i / 10) * 12;
        if (px >= 481 || px + 10 < 0 || py >= 273 || py + 10 < 0) { lost++; continue; }
        psp_cpu.r[PSP_REG_T0] = (uint32_t)(int32_t)(px * 64); psp_cpu.r[PSP_REG_T1] = (uint32_t)(int32_t)(py * 64);
        psp_cpu.r[PSP_REG_T2] = 10; psp_cpu.r[PSP_REG_T3] = 10;
        call(0x08AD438Cu, game_letter, 0, 0, 0);
    }
    w(ICON, x + 6); w(ICON + 4, y + 6); w(ICON + 8, 1); w(ICON + 12, 1);
    call(0x08980EA8u, game_icon, ICON, 0, 0);
}
static int has_text = 1;
static void game_text(void) {
    const uint32_t b = psp_cpu.r[PSP_REG_A0];
    if (!has_text) { psp_cpu.r[PSP_REG_V0] = 0; return; }
    w(TEXT, f(b + 216)); w(TEXT + 4, f(b + 220));
    call(0x08AD33ECu, game_push, TEXT, 0, 0);
    CHECK(f(TEXT) == f(b + 216) && f(TEXT + 4) == f(b + 220), "the text's place stayed changed");
    w(b + 56, 120); w(b + 60, 24); w(b + 224, 120); w(b + 228, 24);
    psp_cpu.r[PSP_REG_V0] = 1;
}
static void game_vertices(void) {
    const uint32_t v = psp_cpu.r[PSP_REG_A1];
    for (uint32_t i = 0; i < psp_cpu.r[PSP_REG_A2]; i++) { vx[nv] = f(v + 20 * i); vy[nv++] = f(v + 20 * i + 4); }
}
static void game_draw(void) {   /* a frame with an 8 px margin, and a tail from the middle towards the speaker, 70 px at most */
    const uint32_t b = psp_cpu.r[PSP_REG_A0];
    const float x = f(b + 216), y = f(b + 220), tw = f(b + 224), th = f(b + 228);
    const float cx = x + tw / 2, cy = y + th / 2;
    float dx = f(b + 188) - cx, dy = f(b + 192) - cy;
    const float d = sqrtf(dx * dx + dy * dy);
    if (d > 70) { dx *= 70 / d; dy *= 70 / d; }
    const float p[4][2] = { { x - 8, y - 8 }, { x + tw + 8, y + th + 8 }, { cx + dx, cy + dy }, { f(b + 56), f(b + 60) } };
    for (uint32_t i = 0; i < 4; i++) { w(VERTS + 20 * i, p[i][0]); w(VERTS + 20 * i + 4, p[i][1]); }
    call(0x08D79F8Cu, game_vertices, 1, VERTS, 3);
    CHECK(NEAR(p[3][0], 120, 0.01f) && NEAR(p[3][1], 24, 0.01f), "a shout's points are counted from %.2f x %.2f", p[3][0], p[3][1]);
}
static float reserved;
static void game_reserve(void) { reserved = f(psp_cpu.r[PSP_REG_A0] + 140); }
static void game_set_text(void) { const uint32_t b = psp_cpu.r[PSP_REG_A0]; if (psp_cpu.r[PSP_REG_A1]) { w(b + 56, 120); w(b + 60, 24); } }

static void bubble(uint32_t kind, float x, float y, float sx, float sy) {
    for (uint32_t a = 0; a < 320; a += 4) psp_write32(BUBBLE + a, 0);
    psp_write32(BUBBLE, kind);
    w(BUBBLE + 96, 1); w(BUBBLE + 136, 12); w(BUBBLE + 140, 12);
    w(BUBBLE + 188, sx); w(BUBBLE + 192, sy); w(BUBBLE + 216, x); w(BUBBLE + 220, y);
}
static void frame(uint32_t draw) {
    nl = nv = lost = 0;
    call(0x089CBC78u, game_text, BUBBLE, 0, 0);
    call(draw, game_draw, BUBBLE, 0, 0);
}

static void sizes(uint32_t kind, uint32_t draw, float x, float y, float sx, float sy) {
    static const int PCT[] = { 100, 90, 80, 70, 60, 50, 40, 30, 25, 20 };
    for (int k = 0; k < 10; k++) {
        const float s = (float)PCT[k] / 100;
        bubble(kind, x, y, sx, sy);
        bubble_size_set(PCT[k]);
        frame(draw);
        frame(draw);                                        /* a second one: nothing shrinks twice */
        CHECK(NEAR(f(BUBBLE + 56), 120 * s, 0.01f) && NEAR(f(BUBBLE + 60), 24 * s, 0.01f), "%d%%: takes %.2f x %.2f", PCT[k], f(BUBBLE + 56), f(BUBBLE + 60));
        CHECK(f(BUBBLE + 216) == x && f(BUBBLE + 188) == sx && f(BUBBLE + 192) == sy && f(BUBBLE + 224) == 120 && f(BUBBLE + 96) == 1 && f(BUBBLE + 136) == 12 && f(BUBBLE + 140) == 12, "%d%%: the bubble stayed changed", PCT[k]);
        if (PCT[k] < 100) CHECK(nl == 20 && !lost, "%d%%: %d letters lost", PCT[k], lost);
        stale = k % 2 ? 4 : -1;
        frame(draw);
        call(0x08AD3B98u, game_letters, LETTERS, 0, 0);
        for (int i = 0; i < nl && nl == 20; i++)
            if (i != stale) CHECK(NEAR(cw[i][0], lx[i] - s, 0.01f) && NEAR(cw[i][1], lx[i] + 11 * s, 0.01f) && NEAR(cw[i][2], ly[i] + 11 * s, 0.01f), "%d%%: letter %d is drawn from %.2f to %.2f", PCT[k], i, cw[i][0], cw[i][1]);
        stale = -1;
        for (int i = 0; i < nl && nl == 20; i++)
            CHECK(NEAR(lx[i], x + (float)(i % 10) * 12 * s, 0.02f) && NEAR(ly[i], y + (float)(i / 10) * 12 * s, 0.02f), "%d%%: letter %d at %.2f, %.2f", PCT[k], i, lx[i], ly[i]);
        CHECK(NEAR(icon[0], x + 6 * s, 0.01f) && NEAR(icon[1], y + 6 * s, 0.01f) && NEAR(icon[2], s, 0.001f) && NEAR(icon[3], s, 0.001f), "%d%%: the icon", PCT[k]);
        CHECK(NEAR(vx[0], x - 8 * s, 0.01f) && NEAR(vy[1], y + 32 * s, 0.01f), "%d%%: the frame", PCT[k]);
        const float cx = x + 60 * s, cy = y + 12 * s;       /* the tail: on the line to the real speaker */
        const float ax = vx[2] - cx, ay = vy[2] - cy, bx = sx - cx, by = sy - cy, len = sqrtf(ax * ax + ay * ay), far = sqrtf(bx * bx + by * by);
        CHECK(NEAR((ax * by - ay * bx) / far, 0, 0.02f) && ax * bx + ay * by > 0, "%d%%: the tail points past the speaker", PCT[k]);
        CHECK(NEAR(len, far < 70 * s ? far : 70 * s, 0.02f), "%d%%: the tail is %.2f long", PCT[k], len);
        call(0x089CABB0u, game_reserve, BUBBLE, 0, 0);
        CHECK(NEAR(reserved, 12 * s, 0.001f) && f(BUBBLE + 140) == 12, "%d%%: the name's room", PCT[k]);
        call(0x089CA124u, game_set_text, BUBBLE, TEXT, 0);
        CHECK(NEAR(f(BUBBLE + 56), 120 * s, 0.01f), "%d%%: a new text takes %.2f", PCT[k], f(BUBBLE + 56));
        call(0x089CA124u, game_set_text, BUBBLE, 0, 0);
        has_text = 0;
        call(0x089CBC78u, game_text, BUBBLE, 0, 0);
        has_text = 1;
        CHECK(NEAR(f(BUBBLE + 56), 120 * s, 0.01f), "%d%%: without a text it shrank to %.2f", PCT[k], f(BUBBLE + 56));
    }
}

int main(void) {
    if (psp_mem_init() != 0) { printf("no memory\n"); return 1; }
    bubble_size_init(100);
    sizes(SPEECH, 0x089CAC9Cu, 200, 100, 180, 200);
    sizes(0x08E2CA58u, 0x089C5080u, 10, 10, 300, 40);
    sizes(0x08E2CB78u, 0x089C5A50u, 385, 250, 470, 262);    /* at the corner: 100% would lose letters here */

    bubble_size_set(50);                                    /* the class with a fixed place: untouched */
    bubble(FIXED, 200, 100, 180, 200);
    nl = 0;
    call(0x089CABB0u, game_reserve, BUBBLE, 0, 0);
    call(0x089CA124u, game_set_text, BUBBLE, TEXT, 0);
    CHECK(reserved == 12 && f(BUBBLE + 56) == 120, "the fixed class changed");
    w(TEXT, 100); w(TEXT + 4, 50); nl = nv = 0;             /* and all other text and drawing */
    call(0x08AD33ECu, game_push, TEXT, 0, 0);
    CHECK(nl == 20 && lx[9] == 208 && icon[2] == 1, "other text changed");
    call(0x08AD3B98u, game_letters, LETTERS, 0, 0);
    CHECK(cw[9][0] == 207 && cw[9][1] == 219, "other letters are drawn from %.2f to %.2f", cw[9][0], cw[9][1]);
    w(VERTS, 7);
    call(0x08D79F8Cu, game_vertices, 1, VERTS, 1);
    CHECK(vx[0] == 7, "other drawing changed");

    printf("test_bubble_size: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
