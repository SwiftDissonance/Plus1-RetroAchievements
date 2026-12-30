/* The port's own windows (menu, prompts, messages) as a picture of its own, as large as the game's
 * picture in the window, so that they are sharp whatever the game is drawn at. main.c draws it when it
 * changes; the window's output (present.c, gl_ge.c) puts it over the game's picture.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_UI_LAYER_H
#define PSP2I_UI_LAYER_H

#include <stdint.h>

/* Drawing: an empty picture of w x h (0xAARRGGBB, alpha not multiplied in), NULL without memory; then _end shows it. */
uint32_t *ui_layer_begin(int w, int h);
void      ui_layer_end(void);
void      ui_layer_hide(void);
unsigned  ui_layer_serial(void);                       /* another one after each change */

/* Showing, any thread: the picture, or NULL when there is none (then nothing to unlock). */
const uint32_t *ui_layer_lock(int *w, int *h, unsigned *serial);
void            ui_layer_unlock(void);

#endif
