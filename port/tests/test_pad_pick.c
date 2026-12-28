/* test_pad_pick.c: the local-player controller pick (host/pad_pick.c) with made-up device lists.
 * Ours, MIT. */
#include "pad_pick.h"

#include <stdio.h>

static int checks, failures;

static void expect(const char *what, int got, int want) {
    checks++;
    if (got != want) { failures++; printf("FAIL %s: got %d, want %d\n", what, got, want); }
}

#define PICK(list, slot) pad_pick(list, (int)(sizeof list / sizeof list[0]), slot, NULL)

int main(void) {
    /* a real run (logged by both copies): the Steam Controller listed first with
     * player index 1, the DualSense second with player index 0 */
    const char *steam = "\\\\?\\HID#VID_28DE&PID_1304&MI_02&Col03#9&bc2669&0&0002#{4d1e55b2}";
    const char *ds = "\\\\?\\HID#{00001124-0000-1000-8000-00805f9b34fb}_VID&0002054c_PID&0ce6#a&2fddf407";
    const pad_pick_dev user[] = { { 2, 1, 1, 1, steam }, { 1, 1, 0, 0, ds } };
    expect("user run, player 1 = the DualSense (index 0)", PICK(user, 1), 1);
    expect("user run, player 2 = the Steam Controller (index 1)", PICK(user, 2), 0);
    expect("user run, player 3 = none", PICK(user, 3), -1);
    expect("user run, player 4 = none", PICK(user, 4), -1);

    /* the same two in the other order and with other ids (another process numbers its own):
     * the same physical controller for each player */
    const pad_pick_dev other[] = { { 7, 1, 0, 0, ds }, { 9, 1, 1, 1, steam } };
    expect("other order, player 1 = the DualSense", PICK(other, 1), 0);
    expect("other order, player 2 = the Steam Controller", PICK(other, 2), 1);

    /* no player indexes at all: the n-th in the list */
    const pad_pick_dev none[] = { { 1, 1, -1, -1, "a" }, { 2, 0, -1, -1, "b" }, { 3, 1, -1, -1, "c" } };
    expect("no indexes, player 1", PICK(none, 1), 0);
    expect("no indexes, player 2", PICK(none, 2), 1);
    expect("no indexes, player 3", PICK(none, 3), 2);
    expect("no indexes, player 4 = none", PICK(none, 4), -1);

    /* one physical controller listed twice (same path): counted once */
    const pad_pick_dev twice[] = { { 1, 1, -1, -1, "a" }, { 2, 1, -1, -1, "a" }, { 3, 1, -1, -1, "b" } };
    expect("listed twice, player 1 = a", PICK(twice, 1), 0);
    expect("listed twice, player 2 = b, not a again", PICK(twice, 2), 2);
    expect("listed twice, player 3 = none", PICK(twice, 3), -1);
    const pad_pick_dev twice_idx[] = { { 1, 1, 0, 0, "a" }, { 2, 1, 1, 1, "a" }, { 3, 1, 2, 2, "b" } };
    expect("listed twice with indexes, player 2 = none (its index is a's repeat)", PICK(twice_idx, 2), -1);
    expect("listed twice with indexes, player 3 = b", PICK(twice_idx, 3), 2);

    /* unknown paths are never treated as repeats */
    const pad_pick_dev nopath[] = { { 1, 1, -1, -1, NULL }, { 2, 1, -1, -1, NULL } };
    expect("no paths, player 2", PICK(nopath, 2), 1);
    const pad_pick_dev empty[] = { { 1, 1, -1, -1, "" }, { 2, 1, -1, -1, "" } };
    expect("empty paths, player 2", PICK(empty, 2), 1);

    /* some indexed, this player's index absent: none, never another player's controller */
    const pad_pick_dev some[] = { { 1, 1, 0, 0, "a" }, { 2, 1, -1, -1, "b" } };
    expect("partly indexed, player 2 = none", PICK(some, 2), -1);

    /* bad input */
    expect("slot 0", pad_pick(user, 2, 0, NULL), -1);
    expect("empty list", pad_pick(user, 0, 1, NULL), -1);
    expect("no list", pad_pick(NULL, 2, 1, NULL), -1);
    const char *why = NULL;
    pad_pick(user, 2, 1, &why);
    checks++;
    if (!why || !why[0]) { failures++; printf("FAIL: no reason given\n"); }

    if (failures) { printf("test_pad_pick: %d of %d checks failed\n", failures, checks); return 1; }
    printf("test_pad_pick: all %d checks passed\n", checks);
    return 0;
}
