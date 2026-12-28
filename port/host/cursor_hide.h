/* The mouse cursor over the game window while a controller is used (main.c): any controller input
 * (a button, or a stick past a small dead zone) hides it; moving the mouse or pressing a mouse
 * button shows it again. Keyboard input changes nothing. Our own windows (the F1 menu, the join and
 * choice prompts) always show it; the mouse camera keeps its own capture.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_CURSOR_HIDE_H
#define PSP2I_CURSOR_HIDE_H

#include <stdint.h>

#define CURSOR_STICK_DEAD 24   /* of 128: a resting stick's drift does not count */

static inline int cursor_stick_moved(uint8_t x, uint8_t y) {
    const int dx = (int)x - 128, dy = (int)y - 128;
    return dx > CURSOR_STICK_DEAD || dx < -CURSOR_STICK_DEAD || dy > CURSOR_STICK_DEAD || dy < -CURSOR_STICK_DEAD;
}

/* Controller input this poll: buttons (PSP bits), the left stick, the right stick. */
static inline int cursor_pad_input(uint32_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) {
    return buttons != 0 || cursor_stick_moved(lx, ly) || cursor_stick_moved(rx, ry);
}

/* The hidden state after an event: mouse movement or a mouse button shows, controller input hides. */
static inline int cursor_next(int hidden, int pad_input, int mouse_input) {
    return mouse_input ? 0 : pad_input ? 1 : hidden;
}

/* Whether the cursor is hidden now: hidden by the controller and none of our windows open. */
static inline int cursor_hide_now(int hidden, int our_window_open) {
    return hidden && !our_window_open;
}

#endif
