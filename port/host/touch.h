/* The buttons on a touch screen (Android): where they are, which fingers hold them, and their picture. Pure code;
 * win_sdl.c gives the fingers, main.c reads the buttons, gl_ge.c shows the picture. A finger on the right half that
 * is on no button turns the camera. MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_TOUCH_H
#define PSP2I_TOUCH_H

#include <stdint.h>

enum { TOUCH_DOWN, TOUCH_MOVE, TOUCH_UP };
void touch_size(int w, int h);                                /* the window, in pixels: positions below are in them */
void touch_finger(int what, int64_t id, float x, float y);
void touch_let_go(void);                                      /* every finger: another window is open now */
/* What the fingers hold: the PSP's buttons (sceCtrl bits), its stick, and how far the camera's finger went since the
 * last call. *menu: 1 when the menu's button was just pressed. Returns 1 while any of it is in use. */
int  touch_read(uint32_t *buttons, uint8_t *ax, uint8_t *ay, float *dx, float *dy, int *menu);

/* The picture: color, alpha as the menu's TOUCH COLOR and OPACITY (menu.h). NULL: no memory. *serial changes with it. */
const uint32_t *touch_picture(int color, int alpha, int *w, int *h, unsigned *serial);
/* The stick's knob, a picture of its own, and its place in the window. */
const uint32_t *touch_knob(int *n, float *x, float *y, float *size);

#endif
