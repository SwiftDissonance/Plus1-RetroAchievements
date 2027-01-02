/* ENHANCED LOCK ON (lockon.h; the game's lock-on traced in private notes, summed up here).
 *
 * The game (traced by lockon, 2026-12-18):
 *   0x08A160A4  (a0 = a character's controller) "is the lock-on active": with the game's option
 *               on TOGGLE (controller +80 = 1) the toggle flag (+83), on HOLD (+80 = 0) whether
 *               the lock-on action (13, the button the game's key settings give it) is held.
 *               The controller's +84 = it reads the pad, +85 = it is blocked.
 *   0x08A32130  (a0 = the character) each frame: if the lock is active, the targeting object
 *               (character +2108) gets lock mode 1 (+12), else 0; a press asks for a target
 *               (+13). The controller is the character's +2184.
 *   0x08A178FC  the targeting update: in lock mode 1 it locks onto the game's chosen enemy in
 *               range and view (the lock flag at targeting +916), also while held with nothing
 *               locked yet; it drops the lock when the enemy leaves range, and when the enemy is
 *               no longer valid (dead) it also sets lock mode 0 itself; in mode 0 it drops the lock.
 * So on HOLD the lock ends at the release. We tell the game the button is still held while a
 * lock is kept (lockon_step), and nothing else: range, view and the choice of enemy stay the game's.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#include "lockon.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdint.h>
#include <string.h>
#include <time.h>

#define FN_LOCK_ACTIVE  0x08A160A4u   /* the controller's "is the lock-on active" */
#define FN_LOCK_UPDATE  0x08A32130u   /* the character's lock-on update */
#define O_CHR_TARGETING 2108u
#define O_CHR_CONTROL   2184u
#define O_CTL_TOGGLE    80u
#define O_CTL_READS_PAD 84u
#define O_CTL_BLOCKED   85u
#define O_TGT_LOCKED    916u

#define SLOTS 8
typedef struct {
    uint32_t ctl, chr;
    lockon_state st;
    uint64_t flip;      /* the frame this slot was stepped in */
    int out, locked;
} slot;

static slot g_slot[SLOTS];
static int g_on, g_installed, g_told_toggle;
static lockon_log_fn g_log;

#if defined(__ANDROID__) && __ANDROID_API__ < 29      /* no timespec_get there */
#define timespec_get(t, base) clock_gettime(CLOCK_REALTIME, (t))
#endif
static double now_s(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static slot *find(uint32_t ctl, int add) {
    for (int i = 0; i < SLOTS; i++) if (g_slot[i].ctl == ctl) return &g_slot[i];
    if (!add) return NULL;
    for (int i = 0; i < SLOTS; i++) if (!g_slot[i].ctl) { g_slot[i].ctl = ctl; return &g_slot[i]; }
    memset(&g_slot[0], 0, sizeof g_slot[0]);   /* full: reuse the first */
    g_slot[0].ctl = ctl;
    return &g_slot[0];
}

static void hook_lock_update(void (*original)(void)) {
    const uint32_t chr = psp_cpu.r[4];
    if (g_on && chr) {
        const uint32_t ctl = psp_read32(chr + O_CHR_CONTROL);
        if (ctl) {
            slot *s = find(ctl, 1);
            if (s->chr != chr) { memset(&s->st, 0, sizeof s->st); s->chr = chr; s->flip = 0; }
        }
    }
    original();
}

static void hook_lock_active(void (*original)(void)) {
    const uint32_t ctl = psp_cpu.r[4];
    original();
    if (!g_on || !ctl) return;
    slot *s = find(ctl, 0);
    if (!s || !s->chr) return;
    if (!psp_read8(ctl + O_CTL_READS_PAD) || psp_read8(ctl + O_CTL_BLOCKED)) return;
    if (psp_read8(ctl + O_CTL_TOGGLE)) {
        if (!g_told_toggle && g_log) g_log("[lockon] the game's lock-on is set to TOGGLE: Enhanced Lock On works only with HOLD");
        g_told_toggle = 1;
        return;
    }
    const uint64_t flip = psp_display_flips();
    if (s->flip != flip || !s->flip) {   /* once per frame: the game asks several times */
        const uint32_t tgt = psp_read32(s->chr + O_CHR_TARGETING);
        const int phys = psp_cpu.r[2] != 0, locked = tgt && psp_read8(tgt + O_TGT_LOCKED);
        const int was_kept = s->st.kept, was_phys = s->st.prev_phys;
        const double t = now_s(), held_for = t - s->st.press_t;
        s->out = lockon_step(&s->st, phys, locked, t);
        s->flip = flip;
        if (g_log) {
            if (phys && !was_phys) g_log("[lockon] press (%s)", locked ? "locked" : "nothing locked");
            if (!phys && was_phys) g_log("[lockon] release after %.2f s (%s): %s", held_for, locked ? "locked" : "nothing locked",
                                         s->st.kept ? "lock kept" : "button let go");
            if (was_kept && !s->st.kept) g_log("[lockon] kept lock ended: %s", locked ? "a tap" : "the enemy is gone");
            if (locked != s->locked) g_log("[lockon] the game %s", locked ? "locked onto an enemy" : "has no lock");
        }
        s->locked = locked;
    }
    psp_cpu.r[2] = (uint32_t)s->out;
}

void lockon_set(int on) {
    if (on != g_on) memset(g_slot, 0, sizeof g_slot);
    g_on = on != 0;
    g_told_toggle = 0;
}

void lockon_init(int on, lockon_log_fn log) {
    g_log = log;
    lockon_set(on);
    if (g_installed) return;
    psp_hook_set(FN_LOCK_ACTIVE, hook_lock_active);
    psp_hook_set(FN_LOCK_UPDATE, hook_lock_update);
    g_installed = 1;
}
