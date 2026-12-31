
#ifndef PSP2I_INPUT_SDL_H
#define PSP2I_INPUT_SDL_H

#include <stdint.h>

#include "pad_bind.h"

int  input_sdl_init(void);
void input_sdl_shutdown(void);

/* buttons: the PSP buttons for the game, by the bindings (input_sdl_set_binds; the defaults until then). */
int  input_sdl_poll(uint32_t *buttons, uint8_t *ax, uint8_t *ay);
void input_sdl_set_binds(const pad_binds *b);

/* Of the last poll: the PSP buttons by the controller's own layout, whatever is bound (our menus and
 * prompts; CIRCLE/CROSS applied), and every input held (PADI_BIT; not a raw joystick's). */
uint32_t input_sdl_own_buttons(void);
uint32_t input_sdl_held(void);

/* Inputs nobody gets until they are released (the press CONTROLLER took for a row). */
void input_sdl_hold_back(uint32_t inputs);

/* The controller used last (else the first one): one of icons.h's IC_*, -1 when there is none. */
int  input_sdl_kind(void);
/* Of the last poll: a controller was used, its sticks well past the middle (a worn one rests beside it). */
int  input_sdl_used_now(void);

/* Only player n's controller (1..4: SDL's player index, on Windows the XInput slot -- the lit LED
 * on an Xbox controller --, else the n-th controller found), or every one (0, the default). Call
 * before input_sdl_init. For several copies on one PC (Plus1.ini input=pad1..pad4). */
void input_sdl_set_player(int n);

void input_sdl_set_swap_circle_cross(int on);

void input_sdl_right_stick(uint8_t *x, uint8_t *y);

int  input_sdl_controller(char *name, uint32_t cap);

#endif
