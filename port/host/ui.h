/* The drawing kit of the port's own windows (the settings menu, its prompts, messages): panels with
 * cut corners, switches, bars, the PSP's button symbols and smooth text. Everything is drawn from
 * shapes here; nothing comes from the game.
 *
 * Positions and sizes are in the PSP's 480x272, whatever the picture's size: a picture as wide as the
 * window gives sharp edges and letters (ui_layer.h).
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_UI_H
#define PSP2I_UI_H

#include <stdint.h>

#include "menu.h"

typedef struct { menu_image *im; float s; } ui;   /* s: the picture's pixels per PSP pixel */

ui   ui_on(menu_image *im);

/* Colours: 0xAARRGGBB. */
#define UI_WHITE   0xFFFFFFFFu
#define UI_TEXT    0xFFEAF4FFu
#define UI_DIM     0xFFA3BBD6u
#define UI_EDGE    0xFFA9C8E6u   /* the panels' pale steel-blue edge */
#define UI_EDGE_LO 0x99608DB8u
#define UI_CYAN    0xFF58D0FFu
#define UI_GREEN   0xFF6BE06Bu
#define UI_AMBER   0xFFFFC83Cu
#define UI_ORANGE  0xFFFF9040u
#define UI_RED     0xFFFF6A62u

/* A box, corners cut by tl, tr, br, bl; filled from `top` to `bot`, with an edge `bw` wide (0: none). */
void ui_box(const ui *u, float x, float y, float w, float h, float tl, float tr, float br, float bl,
            uint32_t top, uint32_t bot, uint32_t edge, float bw);
void ui_round(const ui *u, float x, float y, float w, float h, float r, uint32_t top, uint32_t bot, uint32_t edge, float bw);
void ui_ring(const ui *u, float cx, float cy, float r, float bw, uint32_t c);
void ui_line(const ui *u, float x0, float y0, float x1, float y1, float w, uint32_t c);
void ui_tri(const ui *u, float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c);
/* The whole picture, evenly. */
void ui_dim(const ui *u, uint32_t c);

/* The game's kind of window: navy, see-through, a pale edge, two corners cut. */
void ui_panel(const ui *u, float x, float y, float w, float h);
void ui_title(const ui *u, float x, float y, float w, float h);   /* a window's title strip */
void ui_pick(const ui *u, float x, float y, float w, float h);    /* the picked row */

/* Text (UTF-8, Latin letters): x is the left edge, y the capitals' top; size: the letters' height. */
enum { UI_REGULAR, UI_BOLD };
float ui_text(const ui *u, int font, float size, float x, float y, const char *s, uint32_t c);
float ui_width(int font, float size, const char *s);
/* The same, right-aligned at x; centred on x; cut with "..." where it is wider than max. */
void  ui_text_right(const ui *u, int font, float size, float x, float y, const char *s, uint32_t c);
void  ui_text_mid(const ui *u, int font, float size, float x, float y, const char *s, uint32_t c);
void  ui_text_cut(const ui *u, int font, float size, float x, float y, float max, const char *s, uint32_t c);
/* The next line of s, no wider than max: its bytes (broken at a space where there is one); *next is the
 * rest's start, or the end. */
int   ui_wrap(int font, float size, float max, const char *s, const char **next);

/* What is in the player's hands (icons.h's IC_*) and whether CIRCLE/CROSS is swapped: the prompts below show it. */
void ui_buttons(int kind, int swap);
int  ui_buttons_kind(void);
/* A button's picture, else its name in a cap: `in` is a controller's input (PADI_*), or with IC_KEYS a virtual key. Returns its width. */
float ui_button(const ui *u, float x, float y, int kind, int in);
float ui_button_width(int kind, int in);
/* An icon (icons.h) as wide as size, around cx, cy; alpha 0..1; tint 0: its own colours. */
void ui_icon(const ui *u, float cx, float cy, float size, int icon, float alpha, uint32_t tint);

/* An achievement's sign, r to each side: a cup (unlocked) or a lock. */
void ui_badge(const ui *u, float cx, float cy, float r, int got);
/* The same with its own picture, n x n (0xAARRGGBB); NULL: as ui_badge. */
void ui_badge_picture(const ui *u, float cx, float cy, float r, int got, const uint32_t *px, int n);

/* The prompts' last line: accept and back. */
void ui_prompts(const ui *u, float x, float y);

#endif
