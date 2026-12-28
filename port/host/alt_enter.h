/* Alt+Enter on Linux (win_sdl.c): which Enter events switch fullscreen, which are kept from the game
 * and which pass, as Windows tells them apart (WM_SYSKEYDOWN with Alt, WM_KEYDOWN without). The Enter
 * that switched stays ours until it is let go, whichever of the two keys goes first.
 *
 * When its window loses the focus SDL lets every key go, so a desktop that takes the focus away for
 * the switch makes a held Enter arrive as a new press: such presses, right after, are still the same one.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ALT_ENTER_H
#define PSP2I_ALT_ENTER_H

#include <stdint.h>

enum { AE_PASS, AE_OURS, AE_SWITCH };   /* to the game as Enter; to nobody; switch fullscreen */
#define AE_FOCUS_MS 2000   /* a focus lost this soon after a switch is the switch's own */
#define AE_HELD_MS  700    /* a held key repeats at least this often (its first repeat included) */

typedef struct {
    int      held;        /* the Enter that switched is down */
    int      lost;        /* the focus went right after a switch: a held Enter may come back as a press */
    uint64_t switched, last;   /* ms */
} alt_enter;

/* Enter goes down. alt: Alt without Ctrl (Windows: Ctrl+Alt+Enter, so AltGr too, is a plain Enter);
 * repeat: it was down already. */
static inline int alt_enter_down(alt_enter *a, int alt, int repeat, uint64_t ms) {
    if (a->held) { a->last = ms; return AE_OURS; }
    if (a->lost && ms - a->last <= AE_HELD_MS) { a->last = ms; a->held = 1; return AE_OURS; }
    a->lost = 0;
    if (!alt) return AE_PASS;
    if (repeat) return AE_OURS;   /* Enter first, then Alt: no switch, and the game has this Enter until it goes up */
    a->held = 1;
    a->switched = ms;
    return AE_SWITCH;
}

/* Enter goes up: AE_OURS when the game never had it. */
static inline int alt_enter_up(alt_enter *a) {
    if (!a->held) return AE_PASS;
    a->held = a->lost = 0;
    return AE_OURS;
}

/* The focus came or went (SDL has let the keys go before it says so). */
static inline void alt_enter_focus(alt_enter *a, int gained, uint64_t ms) {
    if (!gained && a->switched && ms - a->switched <= AE_FOCUS_MS) { a->lost = 1; a->last = ms; }
    else if (gained && a->lost) a->last = ms;
}

#endif
