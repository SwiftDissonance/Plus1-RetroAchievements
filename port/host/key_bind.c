/* See key_bind.h. MIT License (see LICENSE at the repository root). Ours. */
#include "key_bind.h"
#include "winkeys.h"

#include <stdio.h>
#include <string.h>

/* The shipped default keys. First: the stick on W/A/S/D, the D-pad on the
   arrows, Circle Space, Cross E, Square and Triangle the left and right mouse buttons, L Shift, R Q,
   Start Tab, Select Enter, first person F. Second (2026-12-24): what the mouse does, for playing without
   one: the D-pad (the camera) on I/J/K/L, Square H, Triangle U. */
static const struct { const char *key; unsigned def[2]; uint32_t psp; } ROW[KB_N] = {
    [KB_UP]           = { "up", { VK_UP, 'I' }, 0x0010 },
    [KB_DOWN]         = { "down", { VK_DOWN, 'K' }, 0x0040 },
    [KB_LEFT]         = { "left", { VK_LEFT, 'J' }, 0x0080 },
    [KB_RIGHT]        = { "right", { VK_RIGHT, 'L' }, 0x0020 },
    [KB_TRIANGLE]     = { "triangle", { VK_RBUTTON, 'U' }, 0x1000 },
    [KB_CIRCLE]       = { "circle", { VK_SPACE }, 0x2000 },
    [KB_CROSS]        = { "cross", { 'E' }, 0x4000 },
    [KB_SQUARE]       = { "square", { VK_LBUTTON, 'H' }, 0x8000 },
    [KB_L]            = { "l", { VK_SHIFT }, 0x0100 },
    [KB_R]            = { "r", { 'Q' }, 0x0200 },
    [KB_START]        = { "start", { VK_TAB }, 0x0008 },
    [KB_SELECT]       = { "select", { VK_RETURN }, 0x0001 },
    [KB_STICK_UP]     = { "stick_up", { 'W' }, 0 },
    [KB_STICK_DOWN]   = { "stick_down", { 'S' }, 0 },
    [KB_STICK_LEFT]   = { "stick_left", { 'A' }, 0 },
    [KB_STICK_RIGHT]  = { "stick_right", { 'D' }, 0 },
    [KB_FIRST_PERSON] = { "first_person", { 'F' }, 0 },
};

static const struct { unsigned vk; const char *name; } KEY_NAMES[] = {
    { VK_UP, "UP" }, { VK_DOWN, "DOWN" }, { VK_LEFT, "LEFT" }, { VK_RIGHT, "RIGHT" },
    { VK_RETURN, "ENTER" }, { VK_SPACE, "SPACE" }, { VK_TAB, "TAB" }, { VK_SHIFT, "SHIFT" },
    { VK_CONTROL, "CTRL" }, { VK_CAPITAL, "CAPS LOCK" }, { VK_INSERT, "INSERT" }, { VK_DELETE, "DELETE" },
    { VK_HOME, "HOME" }, { VK_END, "END" }, { VK_PRIOR, "PAGE UP" }, { VK_NEXT, "PAGE DOWN" },
    { VK_MULTIPLY, "NUM *" }, { VK_ADD, "NUM +" }, { VK_SUBTRACT, "NUM -" }, { VK_DECIMAL, "NUM ." },
    { VK_DIVIDE, "NUM /" }, { VK_OEM_1, "SEMICOLON" }, { VK_OEM_PLUS, "=" }, { VK_OEM_COMMA, "," },
    { VK_OEM_MINUS, "-" }, { VK_OEM_PERIOD, "." }, { VK_OEM_2, "/" }, { VK_OEM_3, "~" }, { VK_OEM_4, "[" },
    { VK_OEM_5, "BACKSLASH" }, { VK_OEM_6, "]" }, { VK_OEM_7, "QUOTE" },
    { VK_LBUTTON, "MOUSE LEFT" }, { VK_RBUTTON, "MOUSE RIGHT" }, { VK_MBUTTON, "MOUSE MIDDLE" },
    { VK_XBUTTON1, "MOUSE 4" }, { VK_XBUTTON2, "MOUSE 5" },
};

void key_name(unsigned vk, char *out, size_t cap) {
    if (!vk) { out[0] = '\0'; return; }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) { snprintf(out, cap, "%c", (char)vk); return; }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) { snprintf(out, cap, "NUM %d", (int)(vk - VK_NUMPAD0)); return; }
    if (vk >= VK_F1 && vk <= VK_F24) { snprintf(out, cap, "F%d", (int)(vk - VK_F1 + 1)); return; }
    for (size_t i = 0; i < sizeof KEY_NAMES / sizeof KEY_NAMES[0]; i++)
        if (KEY_NAMES[i].vk == vk) { snprintf(out, cap, "%s", KEY_NAMES[i].name); return; }
    snprintf(out, cap, "KEY %02X", vk);
}

unsigned key_parse(const char *s) {
    char want[24];
    snprintf(want, sizeof want, "%s", s);
    want[strcspn(want, "\r\n")] = '\0';
    for (char *p = want; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    for (unsigned vk = 1; vk < 256; vk++) {
        char n[24];
        key_name(vk, n, sizeof n);
        if (!strcmp(n, want)) return vk;
    }
    return 0;
}

void key_binds_default(key_binds *b) {
    for (int r = 0; r < KB_N; r++) for (int c = 0; c < 2; c++) b->vk[r][c] = ROW[r].def[c];
}

const char *key_row_key(int row) { return row >= 0 && row < KB_N ? ROW[row].key : "?"; }

int key_row_is(const key_binds *b, int row, unsigned vk) { return vk && (b->vk[row][0] == vk || b->vk[row][1] == vk); }

static int is_bound(const key_binds *b, unsigned vk) {
    for (int r = 0; r < KB_N; r++) if (key_row_is(b, r, vk)) return 1;
    return 0;
}

void key_binds_ini_begin(key_binds *b, key_ini *s) {
    key_binds_default(b);
    s->seen[0] = s->seen[1] = 0;
}

int key_binds_ini_line(key_binds *b, key_ini *s, const char *line) {
    const int c = !strncmp(line, "key2_", 5);
    if (!c && strncmp(line, "key_", 4)) return 0;
    line += 4 + c;
    for (int r = 0; r < KB_N; r++) {
        const size_t n = strlen(ROW[r].key);
        if (strncmp(line, ROW[r].key, n) || line[n] != '=') continue;
        b->vk[r][c] = key_parse(line + n + 1);
        s->seen[c] |= 1u << r;
        return 1;
    }
    return 0;
}

void key_binds_ini_end(key_binds *b, const key_ini *s) {
    unsigned two[KB_N];
    for (int r = 0; r < KB_N; r++) { two[r] = b->vk[r][1]; b->vk[r][1] = 0; }
    const int fp_new = !(s->seen[0] & 1u << KB_FIRST_PERSON);
    if (fp_new) b->vk[KB_FIRST_PERSON][0] = 0;
    /* the lines that are there first, then the defaults of those that are not: one key, one job */
    for (int r = 0; r < KB_N; r++) if ((s->seen[1] & 1u << r) && !is_bound(b, two[r])) b->vk[r][1] = two[r];
    if (fp_new && !is_bound(b, ROW[KB_FIRST_PERSON].def[0])) b->vk[KB_FIRST_PERSON][0] = ROW[KB_FIRST_PERSON].def[0];
    for (int r = 0; r < KB_N; r++) if (!(s->seen[1] & 1u << r) && !is_bound(b, two[r])) b->vk[r][1] = two[r];
}

void key_binds_ini_text(const key_binds *b, int row, int col, char *out, size_t cap) {
    char n[24];
    key_name(b->vk[row][col], n, sizeof n);
    snprintf(out, cap, "key%s_%s=%s", col ? "2" : "", ROW[row].key, n[0] ? n : "none");
}

/* The last key of a row the settings menu cannot do without. */
static int is_last(const key_binds *b, int row, int col) {
    return (row == KB_UP || row == KB_DOWN || row == KB_CIRCLE) && b->vk[row][col] && !b->vk[row][!col];
}

int key_bind_set(key_binds *b, int row, int col, unsigned vk) {
    if (row < 0 || row >= KB_N || col < 0 || col > 1 || !vk) return 0;
    for (int r = 0; r < KB_N; r++)
        for (int c = 0; c < 2; c++) if (r != row && b->vk[r][c] == vk && is_last(b, r, c)) return 0;
    if (b->vk[row][!col] == vk) b->vk[row][!col] = b->vk[row][col];   /* the row's own other key: the two change places */
    for (int r = 0; r < KB_N; r++)
        for (int c = 0; c < 2; c++) if (r != row && b->vk[r][c] == vk) b->vk[r][c] = 0;
    b->vk[row][col] = vk;
    return 1;
}

int key_bind_clear(key_binds *b, int row, int col) {
    if (row < 0 || row >= KB_N || col < 0 || col > 1 || is_last(b, row, col)) return 0;
    b->vk[row][col] = 0;
    return 1;
}

void key_held_set(key_held *h, const key_binds *b, unsigned vk, int down) {
    for (int r = 0; r < KB_N; r++)
        for (int c = 0; c < 2; c++) {
            if (!vk || b->vk[r][c] != vk) continue;
            if (down) h->row[r] |= (uint8_t)(1 << c);
            else h->row[r] &= (uint8_t)~(1 << c);
        }
}

uint32_t key_held_psp(const key_held *h) {
    uint32_t psp = 0;
    for (int r = 0; r < KB_N; r++) if (h->row[r]) psp |= ROW[r].psp;   /* CIRCLE/CROSS swaps the controller only (input_sdl.c) */
    return psp;
}

unsigned key_held_stick(const key_held *h) {
    unsigned s = 0;
    for (int r = KB_STICK_UP; r <= KB_STICK_RIGHT; r++) if (h->row[r]) s |= 1u << (r - KB_STICK_UP);
    return s;
}
