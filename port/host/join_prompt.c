#include "join_prompt.h"
#include "icons.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define P_START    0x0008u
#define P_TRIANGLE 0x1000u
#define P_SQUARE   0x8000u

static const char OSK[2][JP_OSK_ROWS][JP_OSK_COLS + 1] = {
    { "1234567890", "abcdefghij", "klmnopqrst", "uvwxyz-_.@" },
    { "!#$%&*+=?~", "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ()/:" },
};

static int shown(const join_prompt *p, int row) {
    switch (p->mode) {
    case JP_HOST:     return row != JP_ADDR;
    case JP_PASSWORD: return row != JP_ADDR && row != JP_PORT;
    default:          return row != JP_PASS;
    }
}

static int first_field(const join_prompt *p) {
    for (int r = JP_ADDR; r <= JP_PASS; r++) if (shown(p, r)) return r;
    return JP_OK;
}

void jp_open(join_prompt *p, int host, const char *addr, int port) {
    memset(p, 0, sizeof *p);
    p->mode = host ? JP_HOST : JP_JOIN;
    snprintf(p->text[JP_ADDR], sizeof p->text[JP_ADDR], "%s", addr ? addr : "");
    if (port > 0) snprintf(p->text[JP_PORT], sizeof p->text[JP_PORT], "%d", port);
    p->sel = host || p->text[JP_ADDR][0] ? JP_OK : JP_ADDR;
    p->prev = ~0u;
    p->prev_psp = ~0u;
    p->open = 1;
}

void jp_open_password(join_prompt *p, int wrong) {
    memset(p, 0, sizeof *p);
    p->mode = JP_PASSWORD;
    p->wrong = wrong;
    p->sel = JP_PASS;
    p->prev = ~0u;
    p->prev_psp = ~0u;
    p->open = 1;
}

const char *jp_addr(const join_prompt *p) { return p->text[JP_ADDR]; }
const char *jp_pass(const join_prompt *p) { return p->text[JP_PASS]; }

int jp_port(const join_prompt *p) {
    const int v = atoi(p->text[JP_PORT]);
    return v > 0 && v < 65536 ? v : 0;
}

/* Up/down: field to field, and between the fields and the button row; the two buttons sit side by
 * side, so left/right moves between them (side()), never up/down. */
static void move(join_prompt *p, int step) {
    if (p->sel >= JP_OK) {   /* the button row: up to the last field, down to the first */
        int r = step < 0 ? JP_PASS : JP_ADDR;
        while (!shown(p, r)) r += step < 0 ? -1 : 1;
        p->sel = r;
        return;
    }
    int r = p->sel;
    do r += step; while (r >= JP_ADDR && r <= JP_PASS && !shown(p, r));
    p->sel = r < JP_ADDR || r > JP_PASS ? JP_OK : r;
}

static void side(join_prompt *p) { if (p->sel >= JP_OK) p->sel = p->sel == JP_OK ? JP_CANCEL : JP_OK; }

static int answer(join_prompt *p) {
    if (shown(p, JP_PORT) && !jp_port(p)) { p->sel = JP_PORT; return 0; }
    if (shown(p, JP_ADDR) && !p->text[JP_ADDR][0]) { p->sel = JP_ADDR; return 0; }
    if (p->mode == JP_PASSWORD && !p->text[JP_PASS][0]) { p->sel = JP_PASS; return 0; }
    p->open = 0;
    return 1;
}

static int cancel(join_prompt *p) {
    p->open = 0;
    return -1;
}

static int is_field(int row) { return row == JP_ADDR || row == JP_PORT || row == JP_PASS; }

static void type(join_prompt *p, char c) {
    if (!is_field(p->sel)) return;
    char *t = p->text[p->sel];
    const size_t n = strlen(t);
    const size_t cap = p->sel == JP_PORT ? 5 : p->sel == JP_PASS ? JP_PASS_MAX : sizeof p->text[0] - 1;
    if (n >= cap || (p->sel == JP_PORT && (c < '0' || c > '9'))) return;
    t[n] = c;
    t[n + 1] = '\0';
}

static void backspace(join_prompt *p) {
    if (!is_field(p->sel)) return;
    char *t = p->text[p->sel];
    const size_t n = strlen(t);
    if (n) t[n - 1] = '\0';
}

int jp_update(join_prompt *p, uint32_t held, uint32_t latched, uint32_t psp) {
    if (!p->open) return 0;
    if (p->prev == ~0u) { p->prev = held; p->prev_psp = psp; }
    uint32_t press = (held & ~p->prev) | latched;
    const uint32_t ppress = psp & ~p->prev_psp;
    p->prev = held;
    p->prev_psp = psp;

    if (psp & P_START) press &= ~MI_CONFIRM;

    if (p->osk) {
        if (press & MI_UP)    p->osk_y = (p->osk_y + JP_OSK_ROWS - 1) % JP_OSK_ROWS;
        if (press & MI_DOWN)  p->osk_y = (p->osk_y + 1) % JP_OSK_ROWS;
        if (press & MI_LEFT)  p->osk_x = (p->osk_x + JP_OSK_COLS - 1) % JP_OSK_COLS;
        if (press & MI_RIGHT) p->osk_x = (p->osk_x + 1) % JP_OSK_COLS;
        if (ppress & P_SQUARE) backspace(p);
        if (ppress & P_TRIANGLE) p->osk_shift = !p->osk_shift;
        if ((ppress & P_START) || (press & MI_BACK)) { p->osk = 0; return 0; }
        if (press & MI_CONFIRM) type(p, OSK[p->osk_shift][p->osk_y][p->osk_x]);
        return 0;
    }

    if (press & MI_UP)   move(p, -1);
    if (press & MI_DOWN) move(p, 1);
    if (press & (MI_LEFT | MI_RIGHT)) side(p);
    if (press & MI_BACK) return cancel(p);
    if (press & MI_CONFIRM) {
        if (is_field(p->sel)) { p->osk = 1; p->osk_shift = 0; }
        else if (p->sel == JP_OK) return answer(p);
        else return cancel(p);
    }
    return 0;
}

int jp_key(join_prompt *p, int ch) {
    if (!p->open) return 0;
    if (ch == '\r') return p->sel == JP_CANCEL ? cancel(p) : answer(p);
    if (ch == 27) { if (p->osk) { p->osk = 0; return 0; } return cancel(p); }
    if (ch == '\t' || ch == 4) { move(p, 1); return 0; }
    if (ch == 3) { move(p, -1); return 0; }
    if (ch == 5 || ch == 6) { side(p); return 0; }   /* the PC keyboard's left/right */
    if (ch == '\b') { backspace(p); return 0; }
    if (ch > ' ' && ch < 127) type(p, (char)ch);
    return 0;
}

void jp_draw(const join_prompt *p, menu_image *img) {
    if (!p->open) return;
    const ui o = ui_on(img), *u = &o;
    int nf = 0;
    for (int f = JP_ADDR; f <= JP_PASS; f++) nf += shown(p, f);
    const char *say = p->mode == JP_PASSWORD ? (p->wrong ? "Wrong password: try again." : "This room needs a password.")
                    : p->mode == JP_JOIN && p->error[0] ? p->error : NULL;
    const int bad = p->mode != JP_PASSWORD || p->wrong;
    const float w = 320.0f, h = 63.0f + 16.0f * (float)nf + (say ? 13.0f : 0.0f) + (p->osk ? 62.0f : 0.0f), x = (480.0f - w) / 2.0f, y = (272.0f - h) / 2.0f;
    ui_dim(u, 0x70020A18u);
    ui_panel(u, x, y, w, h);
    ui_title(u, x + 0.8f, y + 0.8f, w - 1.6f, 15.0f);
    ui_text(u, UI_BOLD, 9.0f, x + 10.0f, y + 5.0f, p->mode == JP_HOST ? "Host a session" : p->mode == JP_JOIN ? "Join a session" : "Room password", UI_WHITE);

    float ry = y + 21.0f;
    if (say) { ui_text_cut(u, UI_REGULAR, 8.2f, x + 12.0f, ry + 2.0f, w - 24.0f, say, bad ? UI_RED : UI_DIM); ry += 13.0f; }
    for (int f = JP_ADDR; f <= JP_PASS; f++) {
        if (!shown(p, f)) continue;
        const int sel = p->sel == f;
        const float fx = x + 116.0f, fw = f == JP_PORT ? 60.0f : w - 128.0f;
        ui_text(u, sel ? UI_BOLD : UI_REGULAR, 8.6f, x + 12.0f, ry + 3.6f, f == JP_ADDR ? "Host address" : f == JP_PORT ? "Port" : p->mode == JP_HOST ? "Password (optional)" : "Password", sel ? UI_WHITE : UI_DIM);
        ui_box(u, fx, ry, fw, 13.0f, 0, 3, 0, 3, sel ? 0xFF0B2A50u : 0xC0061427u, sel ? 0xFF061B38u : 0xC0061427u, sel ? UI_AMBER : 0x90608DB8u, sel ? 0.8f : 0.5f);
        char t[72];
        snprintf(t, sizeof t, "%s", p->text[f]);
        if (f == JP_PASS) for (char *c = t; *c; c++) *c = '*';
        const char *end = t;                                /* a long one: its end, where the typing is */
        while (*end && ui_width(UI_REGULAR, 8.6f, end) > fw - 14.0f) end++;
        const float tw = ui_text(u, UI_REGULAR, 8.6f, fx + 6.0f, ry + 3.6f, end, UI_WHITE);
        if (sel) ui_box(u, fx + 6.6f + tw, ry + 2.4f, 0.9f, 8.2f, 0, 0, 0, 0, UI_AMBER, UI_AMBER, 0, 0);
        ry += 16.0f;
    }

    const char *name[2] = { p->mode == JP_HOST ? "Host" : p->mode == JP_JOIN ? "Join" : "OK", "Cancel" };
    ry += 2.0f;
    for (int i = 0; i < 2; i++) {
        const float bx = x + 116.0f + (float)i * 66.0f;
        const int sel = p->sel == (i ? JP_CANCEL : JP_OK);
        if (sel) ui_pick(u, bx, ry, 60.0f, 14.0f);
        else ui_box(u, bx, ry, 60.0f, 14.0f, 0, 3.5f, 0, 3.5f, 0xC0102846u, 0xC00A1B33u, UI_EDGE_LO, 0.5f);
        ui_text_mid(u, sel ? UI_BOLD : UI_REGULAR, 8.8f, bx + 30.0f, ry + 4.0f, name[i], sel ? UI_WHITE : UI_TEXT);
    }
    ry += 20.0f;

    if (p->osk) {
        const int kind = ui_buttons_kind();
        for (int r = 0; r < JP_OSK_ROWS; r++)
            for (int c = 0; c < JP_OSK_COLS; c++) {
                const int sel = r == p->osk_y && c == p->osk_x;
                const char ch[2] = { OSK[p->osk_shift][r][c], 0 };
                const float kx = x + 24.0f + (float)c * 27.4f, ky = ry + (float)r * 14.0f;
                if (sel) ui_pick(u, kx, ky, 25.0f, 12.6f);
                else ui_box(u, kx, ky, 25.0f, 12.6f, 0, 2.5f, 0, 2.5f, 0xC0102846u, 0xC00A1B33u, 0x60608DB8u, 0.4f);
                ui_text_mid(u, sel ? UI_BOLD : UI_REGULAR, 8.8f, kx + 12.5f, ky + 3.2f, ch, sel ? UI_WHITE : UI_TEXT);
            }
        ry += JP_OSK_ROWS * 14.0f + 7.0f;
        if (kind == IC_KEYS) { ui_prompts(u, x + 12.0f, ry); return; }   /* these are the controller's: on the keyboard, type */
        float px = x + 12.0f;
        px += ui_button(u, px, ry, kind, PADI_TRIANGLE) + 3.0f; px += ui_text(u, UI_REGULAR, 7.6f, px, ry + 0.8f, p->osk_shift ? "Shift (on)" : "Shift", UI_TEXT) + 9.0f;
        px += ui_button(u, px, ry, kind, PADI_SQUARE) + 3.0f;   px += ui_text(u, UI_REGULAR, 7.6f, px, ry + 0.8f, "Delete", UI_TEXT) + 9.0f;
        px += ui_button(u, px, ry, kind, PADI_START) + 3.0f;    ui_text(u, UI_REGULAR, 7.6f, px, ry + 0.8f, "Done", UI_TEXT);
    } else ui_prompts(u, x + 12.0f, ry + 1.0f);
}
