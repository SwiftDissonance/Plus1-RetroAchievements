/* While the game window has the focus, Windows' Sticky Keys shortcut (Shift pressed five times,
 * SKF_HOTKEYACTIVE) is switched off for this Windows session only (never the saved profile), so L
 * on Shift does not bring up its prompt. Sticky Keys itself is left alone. The user's setting comes
 * back when the window loses the focus, when the game exits, and on a crash.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_STICKYKEYS_H
#define PSP2I_STICKYKEYS_H

#include <stdint.h>

#define STICKY_HOTKEY 0x00000004u   /* SKF_HOTKEYACTIVE */

/* The flag logic (tested in test_menu). *changed: we switched the shortcut off and owe a restore.
 * Each returns the flags to set, or the same flags when there is nothing to do. */
static inline uint32_t sticky_focus(uint32_t flags, int *changed) {
    if (*changed || !(flags & STICKY_HOTKEY)) return flags;   /* already ours, or the user has it off */
    *changed = 1;
    return flags & ~STICKY_HOTKEY;
}
static inline uint32_t sticky_restore(uint32_t flags, int *changed) {
    if (!*changed) return flags;
    *changed = 0;
    return flags | STICKY_HOTKEY;                              /* only our bit: other changes are kept */
}

void stickykeys_focus(int active);   /* the game window got (1) or lost (0) the focus */
void stickykeys_restore(void);       /* exit and crash paths: safe to call more than once, from any thread */

#endif
