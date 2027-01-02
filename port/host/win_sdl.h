/* The game's window on Linux: SDL3 (win_sdl.c). Windows has its own (main.c, gl_wgl.c). */
#ifndef PSP2I_WIN_SDL_H
#define PSP2I_WIN_SDL_H

#include <stdint.h>

#define WIN_SDL_TITLE "\xE2\x88\x9E+1"   /* "∞+1", UTF-8 */

void *win_sdl_window(void);                    /* the window (for gl_platform_attach), or NULL */
void  win_sdl_show(int w, int h, int fullscreen);
void  win_sdl_title(const char *title);        /* UTF-8 */
/* The screen is too small for the first start's window, w x h (a Steam Deck, a small laptop): fullscreen then. */
int   win_sdl_small_screen(int w, int h);
int   win_sdl_size(int *w, int *h);            /* the drawable size in pixels: 0, or -1 */
/* Handles the window's events: each key as Windows' WM_KEYDOWN / WM_KEYUP with its Windows key
 * number (winkeys.h; repeat: it was down already). 1 when the window was closed. */
int   win_sdl_pump(void (*key)(unsigned msg, unsigned vk, int repeat));
/* The mouse, for the port's own windows: what (menu.h PTR_MOVE, PTR_WHEEL_*) and where, in the drawable's pixels. Its
 * buttons, as keys (winkeys.h VK_LBUTTON...): button, with where it was pressed. */
void  win_sdl_on_mouse(void (*mouse)(int what, int x, int y), void (*button)(unsigned vk, int down, int x, int y));
/* Fingers on a touch screen, as touch.h's touch_finger; NULL: none are wanted, the mouse stays one (elsewhere than on
 * Android the mouse then plays a finger: to try it on a PC). */
void  win_sdl_on_touch(void (*finger)(int what, int64_t id, float x, float y));
/* Whether typing is wanted now: on a phone that shows its keyboard. */
void  win_sdl_typing(int on);
/* The mouse camera: 1 hides the cursor and keeps it in the window. How far it moved since the last call; 0: not held. */
void  win_sdl_mouse_hold(int on);
int   win_sdl_mouse_moved(int *dx, int *dy);

#endif
