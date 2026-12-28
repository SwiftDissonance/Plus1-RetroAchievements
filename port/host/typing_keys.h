/* PC typing (main.c, the game's own text keyboard): keys that press the PSP's buttons while that
 * keyboard is open, so a keyboard player reaches what the controller reaches there: the other tabs
 * (emoji, Japanese), the boxes, the speech bubble and the send button. Letters, digits, Space,
 * Enter, Esc and Backspace still type (Backspace deletes, as the game's own delete does); Delete
 * is Cross, to back out of the keyboard's submenus. Outside the text keyboard nothing changes.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_TYPING_KEYS_H
#define PSP2I_TYPING_KEYS_H

#include <stdint.h>

/* Windows virtual-key codes -> PSP button bits (0 = not one of these keys). */
static inline uint32_t typing_pad_bit(unsigned vk) {
    switch (vk) {
    case 0x22: return 0x0200;   /* Page Down: R (the next tab) */
    case 0x21: return 0x0100;   /* Page Up: L (the previous tab) */
    case 0x25: return 0x0080;   /* Left: D-pad left (the keyboard's cursor among its boxes) */
    case 0x27: return 0x0020;   /* Right: D-pad right */
    case 0x26: return 0x0010;   /* Up: D-pad up */
    case 0x28: return 0x0040;   /* Down: D-pad down */
    case 0x2D: return 0x2000;   /* Insert: Circle (choose the highlighted box) */
    case 0x24: return 0x1000;   /* Home: Triangle (the speech bubble) */
    case 0x23: return 0x8000;   /* End: Square (mostly: to the send button) */
    case 0x2E: return 0x4000;   /* Delete: Cross (back out of the keyboard's little submenus) */
    default:   return 0;
    }
}

/* Where one window message goes while the game's text keyboard may be there. ours: a window of our own is
 * open (the settings menu, a prompt): the keyboard works that window, and nothing is typed or pressed in the
 * game's keyboard behind it. open: that keyboard takes characters now; alive: open, or a submenu of its own has
 * the input (only the typing keys' buttons then). A key that went to our window is not typed into the game's
 * keyboard by its auto-repeat once the window is gone: not before it is let go or another key is pressed. */
enum { TYPING_CHAR, TYPING_DOWN, TYPING_UP };                       /* the message */
enum { TYPING_PASS, TYPING_TAKEN, TYPING_TYPE };                    /* not the keyboard's; taken; taken: type the character */
typedef struct { volatile uint32_t pad; unsigned mute; } typing_state;   /* PSP buttons held by typing keys; our window's key */
static inline int typing_route(typing_state *t, int ours, int open, int alive, int what, unsigned vk, int repeat, unsigned menu_vk) {
    if (what == TYPING_UP) {
        t->pad &= ~typing_pad_bit(vk);
        if (t->mute == vk) t->mute = 0;
        return TYPING_PASS;                                         /* releases always reach the game: nothing stays held */
    }
    if (ours) {
        t->pad = 0;
        if (what == TYPING_DOWN) t->mute = vk;
        return TYPING_PASS;
    }
    if (what == TYPING_DOWN && !repeat) t->mute = 0;
    if (!alive) return TYPING_PASS;
    if (what == TYPING_CHAR) return !open ? TYPING_PASS : t->mute ? TYPING_TAKEN : TYPING_TYPE;
    if (open && (vk == menu_vk || (vk >= 0x70 && vk <= 0x87))) return TYPING_PASS;   /* our menu and tools keep their keys (F1..F24) */
    if (!repeat) t->pad |= typing_pad_bit(vk);
    return open || typing_pad_bit(vk) ? TYPING_TAKEN : TYPING_PASS;
}

/* The game's OK or cancel (0x089A5E04) and whether it closes the keyboard [read: 0x089A5E24-0x089A5EB0]: an OK
 * with text pending (+336) only commits it, and the chat keyboard (mode 1, +256) stays for the next line. */
static inline int kb_finish_closes(int ok, uint32_t pending, uint32_t mode) {
    return !ok || (!pending && mode != 1);
}

/* chat_max_chars= in Plus1.ini: the longest chat line, from the game's 20 up to 70 (70 by default). The send copies
 * the line, with the line breaks it puts in, into 80 characters (79 and the end): 70 wide characters (10 a
 * line at 120 px) make 7 lines and 6 breaks, which fit. The network message and a log entry carry 79. */
#define CHAT_MAX_GAME 20
#define CHAT_MAX_CAP  70
#define CHAT_MAX_DEFAULT 70   /* the default (the user, 2026-12-19); the game's own is CHAT_MAX_GAME */
static inline int chat_max_clamp(int v) { return v < CHAT_MAX_GAME ? CHAT_MAX_GAME : v > CHAT_MAX_CAP ? CHAT_MAX_CAP : v; }

/* A sending chat OK waits while the game's 1 s chat cooldown runs, at most CHAT_HOLD_MAX_US from the first
 * try (held_since = 0: not held yet, so it starts now). Returns 1 to keep waiting. */
#define CHAT_HOLD_MAX_US 3000000u
static inline int chat_hold_more(uint64_t held_since, uint64_t now) {
    return held_since == 0 || now - held_since < CHAT_HOLD_MAX_US;
}

#endif
