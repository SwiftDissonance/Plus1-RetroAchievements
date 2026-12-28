/* CONTROLS > KEYBOARD/MOUSE: which keys and mouse buttons work the PSP's controls and first person, two a
 * row. Pure code, as pad_bind.h: menu.c shows and changes the
 * bindings, main.c turns key messages into buttons with them and keeps them in Plus1.ini.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_KEY_BIND_H
#define PSP2I_KEY_BIND_H

#include <stddef.h>
#include <stdint.h>

/* The rows of the page, in its order. */
enum { KB_UP, KB_DOWN, KB_LEFT, KB_RIGHT, KB_TRIANGLE, KB_CIRCLE, KB_CROSS, KB_SQUARE, KB_L, KB_R,
       KB_START, KB_SELECT, KB_STICK_UP, KB_STICK_DOWN, KB_STICK_LEFT, KB_STICK_RIGHT, KB_FIRST_PERSON, KB_N };

typedef struct {
    unsigned vk[KB_N][2];   /* virtual keys (winkeys.h), 0 = none: either one works the row */
} key_binds;

void        key_binds_default(key_binds *b);
const char *key_row_key(int row);                          /* Plus1.ini: "up" for key_up= and key2_up= */
void        key_name(unsigned vk, char *out, size_t cap);  /* on screen and in Plus1.ini; "" for none */
unsigned    key_parse(const char *s);                      /* a name back to its key, 0 when it is none */

/* Reading Plus1.ini: begin, every line (1 = it was a key's line), end. key_*= is the first key of a row,
 * key2_*= the second. A row without a key2_ line (an ini from before them) gets the default unless that key
 * is bound already, and so does first person without its line. */
typedef struct { uint32_t seen[2]; } key_ini;              /* rows whose line was there, by column */
void key_binds_ini_begin(key_binds *b, key_ini *s);
int  key_binds_ini_line(key_binds *b, key_ini *s, const char *line);
void key_binds_ini_end(key_binds *b, const key_ini *s);
void key_binds_ini_text(const key_binds *b, int row, int col, char *out, size_t cap);   /* "key2_up=I" */

/* Binds a key to a row's first (0) or second (1); it leaves the place that held it. key_bind_clear: to none.
 * Both return 0 and change nothing when that would take the last key of UP, DOWN or CIRCLE, which work the
 * settings menu: without a controller there would be no way back. */
int  key_bind_set(key_binds *b, int row, int col, unsigned vk);
int  key_bind_clear(key_binds *b, int row, int col);
int  key_row_is(const key_binds *b, int row, unsigned vk); /* one of the row's two */

/* Whether a key pressed is one of our fixed keys (F4, F11): `own`, unless it is the menu key or bound to a game
 * control (binds: n virtual keys), which go first. */
static inline int key_is_free(unsigned own, unsigned vk, unsigned menu_vk, const unsigned *binds, int n) {
    if (vk != own || menu_vk == own) return 0;
    for (int i = 0; i < n; i++) if (binds[i] == own) return 0;
    return 1;
}

/* The keys held, by row and column: a row stays held until both of its keys are let go. */
typedef struct { uint8_t row[KB_N]; } key_held;
void     key_held_set(key_held *h, const key_binds *b, unsigned vk, int down);
uint32_t key_held_psp(const key_held *h);                  /* the PSP buttons (sceCtrl bits) */
unsigned key_held_stick(const key_held *h);                /* bits 0-3: up, down, left, right */

#endif
