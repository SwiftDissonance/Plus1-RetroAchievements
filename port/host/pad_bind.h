/* CONTROLS > CONTROLLER: which controller buttons work the PSP's buttons, first person and our settings
 * menu. Pure code: input_sdl.c gives the inputs held, menu.c shows and
 * changes the bindings, main.c keeps them in Plus1.ini (pad_*=).
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_PAD_BIND_H
#define PSP2I_PAD_BIND_H

#include <stddef.h>
#include <stdint.h>

/* The inputs of a controller that can be bound (never the sticks, and not Guide / PS: Steam opens its
 * overlay with it), named after the PlayStation's. Held
 * inputs travel as a mask, PADI_BIT(input). */
enum { PADI_NONE, PADI_UP, PADI_DOWN, PADI_LEFT, PADI_RIGHT, PADI_TRIANGLE, PADI_CIRCLE, PADI_CROSS, PADI_SQUARE,
       PADI_L1, PADI_R1, PADI_L2, PADI_R2, PADI_START, PADI_SELECT, PADI_L3, PADI_R3, PADI_SHARE,
       PADI_TOUCHPAD, PADI_PADDLE1, PADI_PADDLE2, PADI_PADDLE3, PADI_PADDLE4, PADI_N };
#define PADI_BIT(i) (1u << (i))

/* The rows of the page, in its order. */
enum { PADR_UP, PADR_DOWN, PADR_LEFT, PADR_RIGHT, PADR_TRIANGLE, PADR_CIRCLE, PADR_CROSS, PADR_SQUARE, PADR_L, PADR_R,
       PADR_START, PADR_SELECT, PADR_FIRST_PERSON, PADR_MENU, PADR_N };

typedef struct {
    uint8_t in[PADR_N][2];   /* PADI_*: either one works the row */
} pad_binds;

void        pad_binds_default(pad_binds *b);
const char *pad_row_key(int row);              /* Plus1.ini: "l" for pad_l= */
const char *pad_input_key(int input);          /* Plus1.ini's fixed names: "l1", "none" */
const char *pad_input_name(int input, int ps); /* on screen: PlayStation names (ps), else Xbox names */

/* Reading Plus1.ini: begin, every line (1 = it was a pad_ row's line; one with an unknown name keeps the
 * default; "guide", from a build before this, is none), end (an input named twice, SETTINGS MENU never empty). */
void pad_binds_ini_begin(pad_binds *b);
int  pad_binds_ini_line(pad_binds *b, const char *line);
void pad_binds_ini_end(pad_binds *b);

/* Binds input to a row's first (0) or second (1); it leaves the row that held it. pad_bind_clear: to none.
 * Both return 0 and change nothing when SETTINGS MENU would be left without any input. */
int pad_bind_set(pad_binds *b, int row, int col, int input);
int pad_bind_clear(pad_binds *b, int row, int col);

/* The PSP buttons (sceCtrl bits) the held inputs press: by the bindings (the game), or by the controller's
 * own layout whatever is bound (our menus and prompts). */
uint32_t pad_binds_psp(const pad_binds *b, uint32_t held);
uint32_t pad_own_psp(uint32_t held);
int      pad_row_held(const pad_binds *b, int row, uint32_t held);

/* SETTINGS MENU pressed? ours: 0 = the game is on screen, 1 = our menu is open, 2 = a prompt of ours is.
 * While one is open the D-pad, face buttons, Start and Select only work it, also when one of them is bound
 * to SETTINGS MENU; so held, none opens the menu again before it is released (*block keeps them). */
int pad_menu_held(const pad_binds *b, uint32_t held, int ours, uint32_t *block);

#endif
