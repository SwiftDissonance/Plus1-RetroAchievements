/* The prompts that show the player's own buttons: every controller has its pictures, the game's sheets and text
 * take them where they should, and nothing else changes. MIT License. Ours. */
#include "../host/icons.h"
#include "../host/key_bind.h"
#include "../host/menu.h"
#include "../host/prompts.h"
#include "../host/winkeys.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/font.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static uint16_t letter(const char *ascii, char mark, uint16_t symbol) {   /* the letter at `mark` once it is `symbol` */
    uint16_t s[80];
    int at = -1, n = 0;
    for (; ascii[n]; n++) { s[n] = (unsigned char)ascii[n]; if (at < 0 && ascii[n] == mark) { at = n; s[n] = symbol; } }
    s[n] = 0;
    return prompts_letter(s, at);
}

static uint32_t call(uint32_t nid, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2; psp_cpu.r[PSP_REG_A3] = a3;
    psp_hle_call(nid);
    return psp_cpu.r[PSP_REG_V0];
}
static int font(uint32_t code, psp_pgf_glyph *g, uint8_t *px, size_t cap) {   /* each letter a full box; the symbols 12 wide */
    if (code >= 0xE000) return -1;                    /* no font has the private ones */
    memset(g, 0, sizeof *g);
    g->w = code == 0x25CB || code == 0xD7 ? 12 : 8; g->h = 12; g->advance[0] = g->w * 64;
    if (px) memset(px, 15, (size_t)(g->w * g->h) < cap ? (size_t)(g->w * g->h) : cap);
    return 0;
}
static uint16_t g_seen;
static void letter_picture(void) { g_seen = (uint16_t)psp_cpu.r[PSP_REG_A1]; }

/* As the game writes "the x button": its call for a letter's picture, then the font's two for the letter it was given. */
static void test_text(int cross) {
    enum { TEXT = 0x08900000, SP_ = 0x08F00000, IMG = 0x08901000, INFO = 0x08902000, BUF = 0x08903000 };
    const char *t = "the * button";
    prompts_text_init();
    for (int i = 0; i <= 12; i++) psp_write16(TEXT + 2 * i, t[i] == '*' ? 0xD7 : (uint8_t)t[i]);
    psp_hook_fn hook = psp_hook_find(0x08AD2DDCu);
    CHECK(hook != NULL);
    if (!hook) return;
    for (int i = 0; i < 12; i++) {
        const uint16_t c = psp_read16(TEXT + 2 * i);
        psp_cpu.r[PSP_REG_SP] = SP_; psp_write32(SP_ + 0x1A8, (uint32_t)i);
        psp_cpu.r[PSP_REG_S4] = TEXT; psp_cpu.r[PSP_REG_S1] = psp_cpu.r[PSP_REG_A1] = c;
        hook(letter_picture);
        CHECK(g_seen == (t[i] == '*' ? (0xE000 | PB_CROSS << 8 | cross) : c) && psp_cpu.r[PSP_REG_S1] == g_seen);
        if (t[i] == '*') break;
    }
    psp_font_set_host(font);
    const uint32_t lib = call(0x67F17ED7, 0, 0, 0, 0), f = call(0xA834319D, lib, 0, 0, 0);
    CHECK(f && call(0xDCC80C2F, f, g_seen, INFO, 0) == 0 && psp_read32(INFO) == 12 && psp_read32(INFO + 4) == 12);
    psp_write32(IMG, 2); psp_write32(IMG + 4, 0); psp_write32(IMG + 8, 0);
    psp_write16(IMG + 12, 16); psp_write16(IMG + 14, 16); psp_write16(IMG + 16, 16); psp_write32(IMG + 20, BUF);
    CHECK(call(0x980F4895, f, g_seen, IMG, 0) == 0);
    int on = 0;
    for (int i = 0; i < 256; i++) on += psp_read8(BUF + i) > 128;
    CHECK(on > 25 && on < 110);                      /* an A, not the font's full box of 144 */
}

int main(void) {
    if (psp_mem_init() != 0) return 1;
    psp_cpu_reset();
    psp_hle_init();
    static uint8_t sign[ICON_SIZE * ICON_SIZE];
    for (int k = 0; k < IC_KEYS; k++)
        for (int i = PADI_UP; i <= PADI_R3; i++) {
            const int icon = icon_of_pad(k, i);
            CHECK(icon > 0 && icon < 256 && icon_picture(icon));
            CHECK(icon_pad_name(k, i)[0]);
            if (!IC_IS_PS(k) && (i == PADI_CIRCLE || i == PADI_CROSS || i == PADI_L1 || i == PADI_START)) CHECK(icon_sign(icon, sign));
        }
    CHECK(icon_of_pad(IC_XBOX, PADI_NONE) == 0 && icon_of_pad(IC_KEYS, PADI_CROSS) == 0 && !icon_picture(0));
    CHECK(!strcmp(icon_pad_name(IC_SWITCH, PADI_CROSS), "B") && !strcmp(icon_pad_name(IC_XBOX, PADI_CROSS), "A"));
    key_binds keys;
    key_binds_default(&keys);
    for (int r = 0; r < KB_N; r++) CHECK(icon_of_key(keys.vk[r][0], 0) > 0 && icon_of_key(keys.vk[r][0], 1) > 0);

    CHECK(menu_prompts_kind(PROMPTS_AUTO, IC_SWITCH) == IC_SWITCH && menu_prompts_kind(PROMPTS_PS, IC_PS4) == IC_PS4);
    CHECK(menu_prompts_kind(PROMPTS_PS, IC_XBOX) == IC_PS5 && menu_prompts_kind(PROMPTS_XBOX, IC_KEYS) == IC_XBOX);
    for (int p = 0; p < PROMPTS_N; p++) CHECK(menu_prompts_parse(menu_prompts_key(p)) == p);
    CHECK(menu_prompts_parse("what\n") == PROMPTS_AUTO);

    /* the PlayStation's: nothing changes */
    int none[PB_N] = { 0 }, xbox[PB_N];
    CHECK(!prompts_set_icons(none));
    CHECK(letter("Press the * button to cancel.", '*', 0xD7) == 0xD7);
    static uint32_t px[1024 * 1024], was[1024 * 1024];
    CHECK(!prompts_draw(1u | 0xFFFF00u, px, 256, 256));

    static const int BUTTON[PB_N] = { PADI_CIRCLE, PADI_CROSS, PADI_TRIANGLE, PADI_SQUARE, PADI_L1, PADI_R1, PADI_START, PADI_SELECT };
    for (int b = 0; b < PB_N; b++) xbox[b] = icon_of_pad(IC_XBOX, BUTTON[b]);
    CHECK(prompts_set_icons(xbox) && !prompts_set_icons(xbox));
    CHECK(letter("Press the * button to cancel.", '*', 0xD7) == (0xE000 | PB_CROSS << 8 | xbox[PB_CROSS]));
    CHECK(letter("* button: Return to title", '*', 0xD7) >> 8 == 0xE1);
    CHECK(letter("Please press * to continue.", '*', 0x25CB) >> 8 == 0xE0);
    CHECK(letter("L button + * button", '*', 0x25A1) >> 8 == 0xE3);
    CHECK(letter("Monomate *3", '*', 0xD7) == 0xD7);
    CHECK(letter("Monomate * 3", '*', 0xD7) == 0xD7);
    CHECK(letter("Monomate*3", '*', 0xD7) == 0xD7);
    CHECK(letter("*", '*', 0xD7) == 0xD7);
    const uint16_t table[] = { 0xD7, 0x25B3, 0x25BD, 0x25A1, 0 }, coded[] = { 0xF802, 0x25CB, 0xF801, ' ', 'O', 'K', 0 };
    for (int i = 0; i < 4; i++) CHECK(prompts_letter(table, i) == table[i]);
    CHECK(prompts_letter(coded, 1) >> 8 == 0xE0);
    CHECK(letter("L button + x", 'L', 'L') == 'L');              /* LB: two letters do not fit */
    int sw[PB_N];
    for (int b = 0; b < PB_N; b++) sw[b] = icon_of_pad(IC_SWITCH, BUTTON[b]);
    prompts_set_icons(sw);
    CHECK(letter("L button + x", 'L', 'L') >> 8 == 0xE4 && letter("Lobby", 'L', 'L') == 'L' && letter("XL button", 'L', 'L') == 'L');
    CHECK(letter("Press ? to", '?', 0x25CB) == (0xE000 | sw[PB_CIRCLE]));

    /* the sheets: only the places of the buttons change, at 1x and at 4x, and not outside the picture */
    prompts_set_icons(xbox);
    for (int k = 1; k <= 4; k *= 4) {
        const int n = 256 * k;
        for (int i = 0; i < n * n; i++) px[i] = was[i] = 0xFF402010u;
        CHECK(prompts_draw(1u | 0xFFFF00u, px, n, n));
        int in = 0, out = 0;
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                if (px[y * n + x] == was[y * n + x]) continue;
                if (y / k >= 34 && y / k < 50) in++; else if (y / k >= 90 || (y / k >= 20 && y / k < 32)) out++;
            }
        CHECK(in > 400 * k * k && !out);
        const uint32_t a = px[(size_t)(42 - 6) * k * n + (size_t)(156 + 28) * k];       /* Cross is A: green (RGBA8) */
        CHECK((a >> 8 & 255) > 150 && (a & 255) < 150 && (a >> 16 & 255) < 60);
        memcpy(was, px, (size_t)n * n * 4);
        CHECK(prompts_draw(1u | 0xFFFF00u, px, n, n));            /* the upscaled sheet has them already: the same again */
        int off = 0;
        for (int i = 0; i < n * n; i++) for (int s = 0; s < 24; s += 8) off += abs((int)(px[i] >> s & 255) - (int)(was[i] >> s & 255)) > 70;
        CHECK(off < 12 * k * k);
    }
    test_text(xbox[PB_CROSS]);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
