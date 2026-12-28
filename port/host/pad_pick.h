/* pad_pick.h: which controller a local player (input=padN) takes, from the device list SDL gives.
 * No SDL here, so the rule can be tested with made-up lists (tests/test_pad_pick.c). Ours, MIT. */
#ifndef PAD_PICK_H
#define PAD_PICK_H

#include <stdint.h>

typedef struct {
    uint32_t    id;          /* SDL's device id (each process numbers its own) */
    int         is_gamepad;  /* SDL_IsGamepad */
    int         js_index;    /* SDL_GetJoystickPlayerIndexForID, -1 = none */
    int         gp_index;    /* SDL_GetGamepadPlayerIndexForID, -1 = none */
    const char *path;        /* SDL_GetJoystickPathForID, NULL = unknown: the same path twice is one
                              * physical controller listed twice, counted once */
} pad_pick_dev;

/* Player `slot` (1..4): the index into d[] of that player's controller, or -1 for none.
 * The rule: the device whose joystick player index is slot-1; if no device has a player index,
 * the slot-th device in the list. A device whose path repeats an earlier one's is left out.
 * *why (if not NULL) gets a short reason for the log. */
int pad_pick(const pad_pick_dev *d, int n, int slot, const char **why);

#endif
