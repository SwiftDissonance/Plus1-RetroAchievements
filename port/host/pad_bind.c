/* See pad_bind.h. MIT License (see LICENSE at the repository root). Ours. */
#include "pad_bind.h"

#include <string.h>

static const struct { const char *key, *ps, *xbox; uint32_t psp; } IN[PADI_N] = {
    [PADI_NONE]     = { "none", "NONE", "NONE", 0 },
    [PADI_UP]       = { "up", "D-PAD UP", "D-PAD UP", 0x0010 },
    [PADI_DOWN]     = { "down", "D-PAD DOWN", "D-PAD DOWN", 0x0040 },
    [PADI_LEFT]     = { "left", "D-PAD LEFT", "D-PAD LEFT", 0x0080 },
    [PADI_RIGHT]    = { "right", "D-PAD RIGHT", "D-PAD RIGHT", 0x0020 },
    [PADI_TRIANGLE] = { "triangle", "TRIANGLE", "Y", 0x1000 },
    [PADI_CIRCLE]   = { "circle", "CIRCLE", "B", 0x2000 },
    [PADI_CROSS]    = { "cross", "CROSS", "A", 0x4000 },
    [PADI_SQUARE]   = { "square", "SQUARE", "X", 0x8000 },
    [PADI_L1]       = { "l1", "L1", "LB", 0x0100 },
    [PADI_R1]       = { "r1", "R1", "RB", 0x0200 },
    [PADI_L2]       = { "l2", "L2", "LT", 0x0100 },
    [PADI_R2]       = { "r2", "R2", "RT", 0x0200 },
    [PADI_START]    = { "start", "START", "START", 0x0008 },
    [PADI_SELECT]   = { "select", "SELECT", "BACK", 0x0001 },
    [PADI_L3]       = { "l3", "L3", "LS", 0 },
    [PADI_R3]       = { "r3", "R3", "RS", 0 },

    [PADI_SHARE]    = { "share", "MIC", "SHARE", 0 },      /* SDL's MISC1: the DualSense's microphone button */
    [PADI_TOUCHPAD] = { "touchpad", "TOUCHPAD", "TOUCHPAD", 0 },
    [PADI_PADDLE1]  = { "paddle1", "PADDLE 1", "PADDLE 1", 0 },
    [PADI_PADDLE2]  = { "paddle2", "PADDLE 2", "PADDLE 2", 0 },
    [PADI_PADDLE3]  = { "paddle3", "PADDLE 3", "PADDLE 3", 0 },
    [PADI_PADDLE4]  = { "paddle4", "PADDLE 4", "PADDLE 4", 0 },
};

static const struct { const char *key; uint8_t def[2]; uint32_t psp; } ROW[PADR_N] = {
    [PADR_UP]           = { "up", { PADI_UP }, 0x0010 },
    [PADR_DOWN]         = { "down", { PADI_DOWN }, 0x0040 },
    [PADR_LEFT]         = { "left", { PADI_LEFT }, 0x0080 },
    [PADR_RIGHT]        = { "right", { PADI_RIGHT }, 0x0020 },
    [PADR_TRIANGLE]     = { "triangle", { PADI_TRIANGLE }, 0x1000 },
    [PADR_CIRCLE]       = { "circle", { PADI_CIRCLE }, 0x2000 },
    [PADR_CROSS]        = { "cross", { PADI_CROSS }, 0x4000 },
    [PADR_SQUARE]       = { "square", { PADI_SQUARE }, 0x8000 },
    [PADR_L]            = { "l", { PADI_L1, PADI_L2 }, 0x0100 },
    [PADR_R]            = { "r", { PADI_R1, PADI_R2 }, 0x0200 },
    [PADR_START]        = { "start", { PADI_START }, 0x0008 },
    [PADR_SELECT]       = { "select", { PADI_SELECT }, 0x0001 },
    [PADR_FIRST_PERSON] = { "first_person", { PADI_R3 }, 0 },
    [PADR_MENU]         = { "menu", { PADI_L3 }, 0 },
};

/* What works our own menus: the inputs with a PSP button of their own, but not L and R. */
#define OWN_KEYS (PADI_BIT(PADI_UP) | PADI_BIT(PADI_DOWN) | PADI_BIT(PADI_LEFT) | PADI_BIT(PADI_RIGHT) | \
                  PADI_BIT(PADI_TRIANGLE) | PADI_BIT(PADI_CIRCLE) | PADI_BIT(PADI_CROSS) | PADI_BIT(PADI_SQUARE) | \
                  PADI_BIT(PADI_START) | PADI_BIT(PADI_SELECT))

void pad_binds_default(pad_binds *b) {
    memset(b, 0, sizeof *b);
    for (int r = 0; r < PADR_N; r++) memcpy(b->in[r], ROW[r].def, 2);
}

const char *pad_row_key(int row) { return row >= 0 && row < PADR_N ? ROW[row].key : "?"; }
const char *pad_input_key(int i) { return i >= 0 && i < PADI_N ? IN[i].key : "none"; }
const char *pad_input_name(int i, int ps) { return i < 0 || i >= PADI_N ? "?" : ps ? IN[i].ps : IN[i].xbox; }

/* The input named at *s (any case), and *s moved past it and the spaces after it; -1 = no such name.
 * "guide" (the Guide / PS button, bound by builds before this) is none. */
static int parse_input(const char **s) {
    const char *p = *s;
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while ((p[n] >= 'a' && p[n] <= 'z') || (p[n] >= 'A' && p[n] <= 'Z') || (p[n] >= '0' && p[n] <= '9')) n++;
    for (int i = 0; i <= PADI_N; i++) {
        const char *key = i < PADI_N ? IN[i].key : "guide";
        size_t k = 0;
        while (k < n && key[k] && (p[k] == key[k] || p[k] + 32 == key[k])) k++;
        if (!n || k != n || key[k]) continue;
        p += n;
        while (*p == ' ' || *p == '\t') p++;
        *s = p;
        return i < PADI_N ? i : PADI_NONE;
    }
    return -1;
}

void pad_binds_ini_begin(pad_binds *b) { pad_binds_default(b); }

int pad_binds_ini_line(pad_binds *b, const char *line) {
    if (strncmp(line, "pad_", 4)) return 0;
    for (int r = 0; r < PADR_N; r++) {
        const size_t n = strlen(ROW[r].key);
        if (strncmp(line + 4, ROW[r].key, n) || line[4 + n] != '=') continue;
        const char *s = line + 5 + n;
        int one = parse_input(&s), two = PADI_NONE;
        if (one >= 0 && *s == ',') { s++; two = parse_input(&s); }
        if (one < 0 || two < 0 || (*s && *s != '\r' && *s != '\n')) return 1;
        b->in[r][0] = (uint8_t)one;
        b->in[r][1] = (uint8_t)two;

        return 1;
    }
    return 0;
}


void pad_binds_ini_end(pad_binds *b) {
    uint8_t *m = b->in[PADR_MENU];

    if (m[1] == m[0]) m[1] = PADI_NONE;
    if (!m[0] && !m[1]) m[0] = PADI_L3;
    uint32_t used = PADI_BIT(m[0]) | PADI_BIT(m[1]);
    for (int r = 0; r < PADR_N; r++) {
        if (r == PADR_MENU) continue;
        for (int c = 0; c < 2; c++) {
            const int i = b->in[r][c];
            if (!i) continue;
            if (used & PADI_BIT(i)) b->in[r][c] = PADI_NONE;
            used |= PADI_BIT(i);
        }
    }
}

int pad_bind_set(pad_binds *b, int row, int col, int input) {
    if (row < 0 || row >= PADR_N || col < 0 || col > 1 || input <= PADI_NONE || input >= PADI_N) return 0;
    if (b->in[row][col] == input) return 1;
    if (b->in[row][!col] == input) {       /* the row's own other input: the two change places */
        b->in[row][!col] = b->in[row][col];
        b->in[row][col] = (uint8_t)input;
        return 1;
    }
    for (int r = 0; r < PADR_N; r++)
        for (int c = 0; c < 2; c++)
            if (b->in[r][c] == input && !pad_bind_clear(b, r, c)) return 0;
    b->in[row][col] = (uint8_t)input;
    return 1;
}

int pad_bind_clear(pad_binds *b, int row, int col) {
    if (row < 0 || row >= PADR_N || col < 0 || col > 1) return 0;
    if (row == PADR_MENU && b->in[row][col] && !b->in[row][!col]) return 0;
    b->in[row][col] = PADI_NONE;
    return 1;
}

int pad_row_held(const pad_binds *b, int row, uint32_t held) {
    held &= ~PADI_BIT(PADI_NONE);
    return (held & (PADI_BIT(b->in[row][0]) | PADI_BIT(b->in[row][1]))) != 0;
}

uint32_t pad_binds_psp(const pad_binds *b, uint32_t held) {
    uint32_t psp = 0;
    for (int r = 0; r < PADR_N; r++) if (ROW[r].psp && pad_row_held(b, r, held)) psp |= ROW[r].psp;
    return psp;
}

uint32_t pad_own_psp(uint32_t held) {
    uint32_t psp = 0;
    for (int i = 1; i < PADI_N; i++) if (held & PADI_BIT(i)) psp |= IN[i].psp;
    return psp;
}

int pad_menu_held(const pad_binds *b, uint32_t held, int ours, uint32_t *block) {
    *block &= held;
    if (ours) *block |= held & (ours == 1 ? OWN_KEYS : ~0u);
    return pad_row_held(b, PADR_MENU, held & ~*block);
}
