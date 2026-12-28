/* pad_pick.c: see pad_pick.h. Ours, MIT. */
#include "pad_pick.h"

#include <stddef.h>
#include <string.h>

static int repeat(const pad_pick_dev *d, int k) {   /* the same physical device as an earlier entry */
    if (!d[k].path || !d[k].path[0]) return 0;
    for (int j = 0; j < k; j++)
        if (d[j].path && !strcmp(d[j].path, d[k].path)) return 1;
    return 0;
}

int pad_pick(const pad_pick_dev *d, int n, int slot, const char **why) {
    const char *dummy;
    if (!why) why = &dummy;
    *why = "no controller for this player";
    if (slot < 1 || !d || n <= 0) return -1;
    int indexed = 0;
    for (int k = 0; k < n; k++) {
        if (repeat(d, k)) continue;
        if (d[k].js_index >= 0) indexed++;
        if (d[k].js_index == slot - 1) { *why = "its joystick player index is this player's"; return k; }
    }
    if (indexed) return -1;
    for (int k = 0, nth = 0; k < n; k++) {
        if (repeat(d, k)) continue;
        if (++nth == slot) { *why = "no player indexes: the n-th device in SDL's list"; return k; }
    }
    return -1;
}
