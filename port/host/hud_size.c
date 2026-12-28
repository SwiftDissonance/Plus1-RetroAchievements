/* A smaller HUD during play (hud_size=). MIT License. Ours.
 *
 * How the game does it: every window on the screen is an object in one tree; its first word is its class.
 * Each frame the game walks the tree twice: to move the windows, which also writes their texts, and to
 * draw them, one call of 0x089F7DA0 for each window. All a window draws goes through 0x08D79F8C as
 * corners in pixels of the 480x272 screen: frames, gauges, digits, buttons and pictures alike.
 *
 * So while a window of the HUD is drawn, every corner is scaled around the corner of the screen it
 * belongs to, and while it writes its text the letters are too (small_text.c). Windows that share a
 * corner of the screen keep their places next to each other, and none can leave the screen.
 *
 * The map in the minimap is no window: it is a piece of the 3D picture with a camera of its own, whose
 * picture is put at a place of the screen (439, 41), cut out by a scissor rectangle over a plain square
 * drawn first. All three get the small size, so that the small map shows as much as the large one. The
 * camera also keeps a scale (1), but the game never uses it: we do, where it moves the picture to its
 * place. The large map has the same camera at another place (240, 160) and is left alone.
 *
 * HIDE HUD leaves the game alone too: the windows are moved and drawn as always, only their corners, letters
 * and icons do not get as far as the game's lists.
 *
 * Not made smaller, because they belong to a place in the world or are not the HUD: damage numbers, chains, level
 * up, the lock-on marker, names, speech bubbles (bubble_size.c), the red glow over the whole screen at low HP,
 * announcements, menus and windows.
 *
 * The messages at the right edge are one window (08E2C330): 32 lines that scroll, and 32 numbered ones that stay
 * until a mission changes them. The missions write their multipliers there, a name and a number below it, as texts of
 * their own from the disc. MULTIPLIER TEXT off leaves out those two lines while the window writes its text.
 *
 * The timer of a mission is a window of a class that notices use too; its style tells them apart. TIMER off
 * leaves the window out as HIDE HUD does; the game counts on. */
#include "hud_size.h"
#include "bubble_size.h"
#include "small_text.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <math.h>

#define FN_WINDOW    0x089F7DA0u   /* (window): draws one */
#define FN_VERTICES  0x08D79F8Cu   /* (kind, vertices, count): in the layout set before */
#define FN_SCISSOR   0x08DAD748u   /* (x, y, width, height) */
#define FN_MAP_BACK  0x08969BE8u   /* the square under the map, minimap or large */
#define FN_MAP_MOVE  0x089694D4u   /* (the map's camera): every frame */
#define FN_MAP_SMALL 0x089693F4u   /* (the map's camera): puts its picture where the minimap is */
#define FN_PICTURE_AT 0x08AFE060u  /* (camera; x, y from -1 to 1; scale x, y) */
#define FN_LENS      0x08AFCF3Cu   /* (matrix, .., .., .., those four numbers): the picture, then moved to its place */
#define FN_MOVE      0x08D7AD18u   /* (matrix; x, y, z): makes one that moves */

#define FN_LINE      0x089C2178u   /* (line, the window's place): writes one line of the messages */
#define FN_PLACE     0x08A60B54u   /* the name of a place, with its line */

#define LAYOUT       0x08EE2284u   /* what a vertex is: 0 = x, y; 1 = x, y, colour; 2 = x, y, colour, u, v */
#define MAP_STATE    0x08ED34D0u   /* -> +136: bit 4 = the large map */
#define C_PLACE      288u          /* in the camera behind it (+4): the four numbers */
#define C_MODE       64u           /* the map's camera: 0 = the minimap */

#define VT_MAP       0x08E20F00u   /* the map in the 3D picture: sets the scissor rectangle */
#define VT_PLAYER    0x08E2B160u   /* the player's own part around the HP window: draws the red glow over the whole screen when HP are low */

#define VT_MESSAGES  0x08E2C330u   /* the messages at the right edge */
#define FN_MESSAGES  0x089C20B4u   /* its text function */
#define M_NUMBERED   3848u         /* its numbered lines, behind those that scroll */
#define M_LINE       116u          /* the size of a line; it starts with its text */
#define M_LINES      32u
#define M_LETTERS    48u

#define VT_NOTICE    0x08E2D240u   /* a line of text in a frame: timers, and notices */
#define FN_NOTICE    0x089CE544u   /* its text function */
#define N_STYLE      156u
#define STYLE_TIMER  2u            /* 00:00:00, below the minimap; only timers have it */
#define STYLE_TIMER2 11u           /* the same at the bottom, while the game itself hides the HUD */

#define SCREEN_W 480.0f
#define SCREEN_H 272.0f
#define MAX_VERTICES 1024u

/* The windows of the HUD: the class, the corner (or the middle of an edge), the function that writes its text (0 = it has none). The names are
 * the game's own for their pictures. */
static const struct { uint32_t vt; float x, y; uint32_t text; } PIECES[] = {
    { 0x08E2BA90u, 0,        SCREEN_H, 0x089BAE40u },   /* HP, PP, level and name: the player's and the party's */
    { 0x08E2C038u, 0,        SCREEN_H, 0 },             /* the status pictures beside each of them: ailments and boosts */
    { VT_PLAYER,   0,        SCREEN_H, 0x089B9324u },   /* only the picture its text function puts out, not the glow */
    { 0x08E2A480u, 0,        0,        0x089B0FB4u },   /* the target: an enemy or an item */
    { 0x08E29FB0u, SCREEN_W, 0,        0 },             /* rader_map: the minimap's frame */
    { 0x08E2A1C0u, SCREEN_W, 0,        0 },             /* direction: its compass */
    { VT_MAP,      SCREEN_W, 0,        0 },
    { 0x08E2C958u, SCREEN_W, 0,        0x089C478Cu },   /* door_lock: the key cards held and their numbers, one window a row */
    { VT_MESSAGES, SCREEN_W, SCREEN_H / 2, FN_MESSAGES },   /* between the minimap and the palette, which both make room */
    { 0x08E2FFF8u, SCREEN_W, SCREEN_H, 0 },             /* action_pallet: the buttons and what is equipped */
    { 0x08E2FD3Cu, SCREEN_W, SCREEN_H, 0x089E4248u },   /* action_pallet_help: what the buttons do */
    { 0x08E2FAFCu, SCREEN_W, SCREEN_H, 0x089E2170u },   /* change_pallet: the palette, open */
    { 0x08E2FC60u, SCREEN_W, SCREEN_H, 0 },             /* small_help: the two buttons of a mirage blast, while its gauge is full */
    { 0x08E302E8u, SCREEN_W, SCREEN_H, 0 },             /* just_square ..: the ring around a button */
    { 0x08E30240u, SCREEN_W, SCREEN_H, 0 },             /* action_pallet_..button_press: the flash of a button */
};
enum { N_PIECES = sizeof PIECES / sizeof PIECES[0] };

/* What HIDE HUD leaves out besides. */
static const uint32_t WORLD[] = {
    0x08E2CC58u, 0x08E2CA58u, 0x08E2CB78u,   /* speech bubbles: speech, shout, thought */
    0x08E2A5E8u,                             /* lock_open ..: the lock-on marker */
    0x08E2A8D0u, 0x08E2AB90u,                /* damage, EXP and level up; chains */
    0x08E4E370u,                             /* names of shops and counters */
};

static int g_hidden, g_drop;       /* HIDE HUD is on; what is drawn now is left out */
static int g_multipliers = 1;      /* MULTIPLIER TEXT */
static int g_timer = 1;            /* TIMER */
static uint32_t g_messages;        /* the window of the messages, while it writes its text */
static float g_scale = 1.0f, g_map_scale = 1.0f;   /* g_map_scale: the one the map's camera has */
static int g_pct = 100;
static int g_in;                   /* a window of the HUD is being drawn: around which corner */
static float g_x, g_y;
static psp_hook_fn g_next_vertices;   /* bubble_size.c's, which was there first */

static uint32_t arg(int k) { return psp_cpu.r[PSP_REG_A0 + k]; }

int hud_corner(uint32_t window_class, float *x, float *y) {
    for (int k = 0; k < N_PIECES; k++)
        if (PIECES[k].vt == window_class) { *x = PIECES[k].x; *y = PIECES[k].y; return 1; }
    return 0;
}

int hud_hidden_class(uint32_t window_class) {
    float x, y;
    for (unsigned k = 0; k < sizeof WORLD / sizeof WORLD[0]; k++) if (WORLD[k] == window_class) return 1;
    return hud_corner(window_class, &x, &y);
}

/* The same for a window: the timers' class is not enough. */
static int corner_of(uint32_t w, float *x, float *y) {
    const uint32_t vt = psp_read32(w);
    if (vt != VT_NOTICE) return hud_corner(vt, x, y);
    const uint32_t style = psp_read32(w + N_STYLE);
    *x = SCREEN_W;
    *y = style == STYLE_TIMER ? 0 : SCREEN_H;
    return style == STYLE_TIMER || style == STYLE_TIMER2;
}

static int is_hidden(uint32_t w) {
    float x, y;
    const uint32_t vt = psp_read32(w);
    if (vt == VT_NOTICE) return (g_hidden || !g_timer) && corner_of(w, &x, &y);
    return g_hidden && hud_hidden_class(vt);
}

static void dropped(void (*original)(void)) {
    g_drop = 1;
    small_text_drop(1);
    original();
    small_text_drop(0);
    g_drop = 0;
}

static void around(float x, float y) { g_in = 1; g_x = x; g_y = y; small_text_begin(x, y, x, y, g_pct); }
static void around_end(void) { g_in = 0; small_text_end(); }

static void hook_window(void (*original)(void)) {
    const uint32_t w = arg(0);
    float x, y;
    if (!g_drop && w && is_hidden(w)) { dropped(original); return; }
    if (g_pct == 100 || g_in || !w || psp_read32(w) == VT_PLAYER || !corner_of(w, &x, &y)) { original(); return; }
    around(x, y);
    original();
    around_end();
}

/* The letters of a line, without the game's codes (0xF703 has two words more: a colour). */
static uint32_t line_letters(uint32_t line, uint16_t out[M_LETTERS]) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < M_LETTERS; k++) {
        const uint16_t c = psp_read16(line + 2 * k);
        if (!c) break;
        if (c == 0xF703) k += 2;
        else if (c < 0xF000 || c > 0xF8FF) out[n++] = c;
    }
    return n;
}

/* "XP Multiplier", "Drop Multiplier" on the English disc; on the Japanese one the names end in U+500D U+7387. The
 * number may follow. */
static int names_multiplier(uint32_t line) {
    static const char EN[] = "Multiplier";
    uint16_t t[M_LETTERS];
    const uint32_t n = line_letters(line, t);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t i = 0;
        while (EN[i] && k + i < n && t[k + i] == (uint16_t)EN[i]) i++;
        if (!EN[i] || (k + 1 < n && t[k] == 0x500D && t[k + 1] == 0x7387)) return 1;
    }
    return 0;
}

/* "200%", in the letters of either disc */
static int is_percentage(uint32_t line) {
    uint16_t t[M_LETTERS];
    const uint32_t n = line_letters(line, t);
    if (n < 2 || (t[n - 1] != '%' && t[n - 1] != 0xFF05)) return 0;
    for (uint32_t k = 0; k + 1 < n; k++)
        if ((t[k] < '0' || t[k] > '9') && (t[k] < 0xFF10 || t[k] > 0xFF19)) return 0;
    return 1;
}

static int is_multiplier(uint32_t line) {
    const uint32_t first = g_messages + M_NUMBERED;
    if (line < first || line >= first + M_LINES * M_LINE) return 0;   /* one that scrolls */
    return names_multiplier(line) || (line > first && is_percentage(line) && names_multiplier(line - M_LINE));
}

static void hook_line(void (*original)(void)) {
    if (g_multipliers || g_drop || !g_messages || !is_multiplier(arg(0))) { original(); return; }
    dropped(original);
}

static void text_of(uint32_t w, void (*original)(void)) {
    g_messages = w && psp_read32(w) == VT_MESSAGES ? w : 0;
    original();
    g_messages = 0;
}

static void hook_text(void (*original)(void)) {   /* menus share some of these functions: the class decides */
    const uint32_t w = arg(0);
    float x, y;
    if (w && is_hidden(w)) { dropped(original); return; }
    if (g_pct == 100 || !w || !corner_of(w, &x, &y)) { text_of(w, original); return; }
    small_text_begin(x, y, x, y, g_pct);
    text_of(w, original);
    small_text_end();
}

static void vertices_on(void (*original)(void)) {
    if (g_next_vertices) g_next_vertices(original);
    else original();
}

/* The game may keep what it draws from: it gets its corners back. */
static void hook_vertices(void (*original)(void)) {
    static float was[2 * MAX_VERTICES];
    const uint32_t v = arg(1), n = arg(2);
    if (g_drop) return;
    if (!g_in || !v || n > MAX_VERTICES) { vertices_on(original); return; }
    const uint32_t layout = psp_read32(LAYOUT), size = layout == 2 ? 20u : layout == 1 ? 12u : 8u;
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t a = v + k * size;
        was[2 * k] = psp_read_f32(a);
        was[2 * k + 1] = psp_read_f32(a + 4);
        psp_write_f32(a, scale_map(was[2 * k], g_x, g_x, g_scale));
        psp_write_f32(a + 4, scale_map(was[2 * k + 1], g_y, g_y, g_scale));
    }
    vertices_on(original);
    for (uint32_t k = 0; k < n; k++) {
        psp_write_f32(v + k * size, was[2 * k]);
        psp_write_f32(v + k * size + 4, was[2 * k + 1]);
    }
}

static void hook_scissor(void (*original)(void)) {
    uint32_t *r = psp_cpu.r;
    const int32_t x = (int32_t)arg(0), y = (int32_t)arg(1), w = (int32_t)arg(2), h = (int32_t)arg(3);
    if (g_drop && w < 480) {   /* the map is drawn after this: into a pixel beside the screen */
        r[PSP_REG_A0] = 480; r[PSP_REG_A1] = 0; r[PSP_REG_A2] = 1; r[PSP_REG_A3] = 1;
    } else if (g_in && w > 0 && h > 0 && w < 480) {   /* 480: the whole screen */
        const long x0 = lroundf(scale_map((float)x, g_x, g_x, g_scale)), x1 = lroundf(scale_map((float)(x + w), g_x, g_x, g_scale));
        const long y0 = lroundf(scale_map((float)y, g_y, g_y, g_scale)), y1 = lroundf(scale_map((float)(y + h), g_y, g_y, g_scale));
        r[PSP_REG_A0] = (uint32_t)x0;
        r[PSP_REG_A1] = (uint32_t)y0;
        r[PSP_REG_A2] = (uint32_t)(x1 - x0);
        r[PSP_REG_A3] = (uint32_t)(y1 - y0);
    }
    original();
}

static int large_map(void) {
    const uint32_t m = psp_read32(MAP_STATE);
    return m && (psp_read32(m + 136) & 4);
}

static void hook_map_back(void (*original)(void)) {
    if (g_hidden && !large_map()) { dropped(original); return; }
    if (g_pct == 100 || g_in || large_map()) { original(); return; }
    around(SCREEN_W, 0);
    original();
    around_end();
}

static void hook_place(void (*original)(void)) {
    if (g_hidden) dropped(original);
    else original();
}

static uint32_t g_map_place;       /* where the map's camera keeps them */
static float g_lens = 1.0f;        /* while its lens is made: the scale */
static int g_placing;
static void hook_map_small(void (*original)(void)) {
    g_placing = 1;
    original();
    g_placing = 0;
    g_map_scale = g_scale;
}

static void hook_picture_at(void (*original)(void)) {
    if (g_placing && g_scale != 1.0f) {
        float *f = psp_cpu.f;   /* 12 to 15: x, y, scale x, scale y; -1 to 1 across the screen */
        f[12] = scale_map(f[12], 1.0f, 1.0f, g_scale);
        f[13] = scale_map(f[13], -1.0f, -1.0f, g_scale);
        f[14] *= g_scale;
        f[15] *= g_scale;
    }
    if (g_placing && arg(0)) g_map_place = psp_read32(arg(0) + 4) + C_PLACE;
    original();
}

static void hook_lens(void (*original)(void)) {
    const uint32_t place = psp_cpu.r[PSP_REG_T0];
    if (place && place == g_map_place) g_lens = psp_read_f32(place + 8);
    original();
    g_lens = 1.0f;
}

static void hook_move(void (*original)(void)) {
    const uint32_t m = arg(0);
    original();
    if (g_lens == 1.0f) return;
    psp_write_f32(m, psp_read_f32(m) * g_lens);                /* across and down, around the middle, before the move */
    psp_write_f32(m + 20, psp_read_f32(m + 20) * g_lens);
}

/* The game places the minimap's picture when it changes from the large map; a new size has to go there too. */
static void hook_map_move(void (*original)(void)) {
    const uint32_t c = arg(0);
    original();
    if (g_map_scale != g_scale && c && !psp_read8(c + C_MODE)) {
        const uint32_t v0 = psp_cpu.r[PSP_REG_V0], v1 = psp_cpu.r[PSP_REG_V1];
        psp_call_guest(FN_MAP_SMALL, c, 0, 0);
        psp_cpu.r[PSP_REG_V0] = v0;
        psp_cpu.r[PSP_REG_V1] = v1;
        g_map_scale = g_scale;
    }
}

void hud_hide_set(int on) {
    g_hidden = on;
    bubble_hide_text(on);
}

void hud_multipliers_set(int on) { g_multipliers = on; }
void hud_timer_set(int on) { g_timer = on; }

void hud_size_set(int pct) {
    g_pct = pct >= 100 ? 100 : pct < HUD_PCT_MIN ? HUD_PCT_MIN : pct;
    g_scale = (float)g_pct / 100.0f;
}

void hud_size_init(int pct) {
    hud_size_set(pct);
    g_next_vertices = psp_hook_find(FN_VERTICES);
    psp_hook_set(FN_VERTICES, hook_vertices);
    psp_hook_set(FN_WINDOW, hook_window);
    psp_hook_set(FN_SCISSOR, hook_scissor);
    psp_hook_set(FN_MAP_BACK, hook_map_back);
    psp_hook_set(FN_MAP_SMALL, hook_map_small);
    psp_hook_set(FN_PICTURE_AT, hook_picture_at);
    psp_hook_set(FN_MAP_MOVE, hook_map_move);
    psp_hook_set(FN_LENS, hook_lens);
    psp_hook_set(FN_MOVE, hook_move);
    psp_hook_set(FN_PLACE, hook_place);
    psp_hook_set(FN_LINE, hook_line);
    psp_hook_set(FN_NOTICE, hook_text);
    for (int k = 0; k < N_PIECES; k++)
        if (PIECES[k].text) psp_hook_set(PIECES[k].text, hook_text);
}
