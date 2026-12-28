/* First person on a controller button (STATUS 6ab) and model rotation on the right stick (6ac).
 *
 * The game (traced by controls, 2026-12-21, from the recompiled EBOOT and RAM of a test run):
 *   Buttons reach the game as "actions": 0x08ACF328 (a1 = action) asks "is the action's button
 *   held", 0x08ACF390 "just pressed". Each action's button is a bit of the game's own pad word,
 *   table at 0x08ED8EE8 (+4 + 4 * action = the bit). In that word L is bit 5 and R bit 7 (the
 *   PSP-to-game table at 0x08E85454). Action 13 is the lock-on button: L by default (the defaults
 *   at 0x08E3EBC8), R when the game's L/R option is swapped (0x08A30F84 moves actions 12 and 13
 *   between bits 5 and 7; some saves have it swapped).
 *   Every action query passes a mask that must meet the game's input gate word at 0x08ED8FCC
 *   (the character's controls use bit 2): while the game's own menus or talk have the pad, the gate
 *   lacks it and every such query answers "not held".
 *   0x08A15D60 (a0 = a character's controller) is the game's test for first person: the controller
 *   reads the pad (+84 = 1), action 13 is held, and a D-pad direction (actions 7 to 10) was just
 *   pressed (each through the gate, mask 2). The character's control code asks it where first
 *   person can start or end: 0x08A301D8 "enter?" (only with bit 0x10000 of the character's +568),
 *   after which the character's flag word +2016 gets bit 4 (0x08A2A6DC, mask 16) and a sound;
 *   0x08A30228 "leave?" (the same test, or Cross: 0x08A15E20), after which bit 4 is cleared. (A
 *   second use, 0x08A31234 then 0x08A312C0 setting bit 3 of +2178, was not seen in our runs.)
 *   So the first-person button answers that test "yes" for one game frame, the first frame the game
 *   asks with the gate open after the press: to the game it is the player pressing the lock-on button
 *   and a D-pad direction there, with whatever button the L/R option gives the lock-on. Where the game
 *   does not ask, or its gate is shut (menus, talking, scenes), the press is dropped after
 *   FPVIEW_WAIT_VB. Seen in a test run (L/R swapped, the city): R + Up in and out,
 *   L + Up nothing, the button in and out, Cross out.
 *
 *   The model view (a camera object's update, 0x08B240D8, called through its object's table):
 *   with action 17 (Square) held it reads the analog stick (0x08D5B334, the call at 0x08B241AC)
 *   and the D-pad, and the stick turns (x) and moves (y) the view; without Square it reads nothing.
 *   This is the only place in the game that reads the stick under Square: the stick is read
 *   through 0x08ACF4C8, 0x08ACF58C, 0x08D5B3D8 and 0x08D5B334, called from 0x088B6124, 0x08998950,
 *   0x0899ABCC, 0x08A163F0, 0x08A165DC and 0x08A16610 (first person), 0x08ACF898 and 0x08B31160;
 *   none of the others reads it with Square held (0x0899ABCC reads it only with Square NOT held).
 *   Seen in test runs: character creation (Square + left stick and the right stick alone both turn
 *   the model) and the Continue screen (the game reads the stick there but nothing turns). There the
 *   right stick alone does what Square + the left stick does.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#include "fpview.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <math.h>
#include <string.h>

#define FN_FP_COMBO      0x08A15D60u   /* the game's "lock-on held + D-pad pressed" test */
#define FN_CHR_FLAGS     0x08A2A6DCu   /* a0 = the character, a1 = bits, a2 = on/off: its flag word +2016 */
#define O_CHR_FLAGS      2016u
#define CHR_FLAG_FP      16u           /* first person */
#define GAME_INPUT_GATE  0x08ED8FCCu   /* the game's input gate: bit 2 = the character's controls get the pad */
#define GATE_CONTROLS    2u
#define FN_ACTION_HELD   0x08ACF328u   /* a1 = action: its button held */
#define FN_STICK_READ    0x08D5B334u   /* a0 = &x, a1 = &y: the analog stick */
#define RA_VIEW_SQUARE   0x08B24194u   /* the model view's "Square held?" returns here */
#define RA_VIEW_STICK    0x08B241B4u   /* the model view's stick read returns here */
#define ACT_SQUARE_VIEW  17
#define O_CTL_READS_PAD  84u

static fpview_req    g_req;
static fpview_log_fn g_log;
static int           g_installed;
static uint8_t       g_rx = 128, g_ry = 128;
static int           g_view_forced;      /* this frame's model view: Square answered held for the right stick */
static uint64_t      g_view_flip;        /* the last game frame the model view asked for Square (+1) */
static uint64_t      n_forced, n_entered, n_dropped, n_view;
static int           g_view_log;         /* model-view stick lines logged since the view came on */
static uint32_t      g_fp_chr;           /* the character the game last put in first person (0 = none) */

static void hook_fp_combo(void (*original)(void)) {
    const uint32_t ctl = psp_cpu.r[4];
    original();
    const int was_pending = g_req.pending;
    const int yes = fpview_req_ask(&g_req, psp_sched_vblank_count(), psp_display_flips(),
                                   ctl && psp_read8(ctl + O_CTL_READS_PAD) == 1 && (psp_read32(GAME_INPUT_GATE) & GATE_CONTROLS));
    if (was_pending && !g_req.pending && !yes) {
        n_dropped++;
        if (g_log) g_log("[fp] first-person button: not now (the game did not ask in time)");
    }
    if (yes && !psp_cpu.r[2]) {
        psp_cpu.r[2] = 1;
        if (was_pending) { n_forced++; if (g_log) g_log("[fp] first-person button: the game asked, told yes"); }
    }
}

static void hook_chr_flags(void (*original)(void)) {
    const uint32_t chr = psp_cpu.r[4], bits = psp_cpu.r[5], on = psp_cpu.r[6] & 0xFF;
    const int was = chr && (psp_read32(chr + O_CHR_FLAGS) & CHR_FLAG_FP);
    original();
    if (bits != CHR_FLAG_FP || !chr || !g_log) return;
    if (on && !was) { n_entered++; g_fp_chr = chr; g_log("[fp] the game entered first person"); }
}

static void hook_action_held(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], action = psp_cpu.r[5];
    original();
    if (ra != RA_VIEW_SQUARE || action != ACT_SQUARE_VIEW) return;
    if (!fpview_view_active()) { g_view_log = 0; n_view = 0; if (g_log) g_log("[fp] a model view (Square + stick) is on"); }
    g_view_flip = psp_display_flips() + 1;
    g_view_forced = 0;
    if (g_rx == 128 && g_ry == 128) return;
    if (!psp_cpu.r[2]) { psp_cpu.r[2] = 1; g_view_forced = 1; }
    else g_view_forced = 2;   /* Square really held: the right stick wins only where it is pushed further */
}

static void hook_stick_read(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[31], px = psp_cpu.r[4], py = psp_cpu.r[5];
    original();
    if (ra != RA_VIEW_STICK) return;
    if (g_view_log < 3 && g_log) {   /* the first reads of each view: what the game's stick gave */
        g_view_log++;
        g_log("[fp] model view stick: game %.2f,%.2f, right stick %u,%u%s", psp_read_f32(px), psp_read_f32(py), g_rx, g_ry,
              g_view_forced == 1 ? " (Square from the right stick)" : g_view_forced == 2 ? " (Square held)" : "");
    }
    if (!g_view_forced) return;
    const float x = fpview_axis((int)g_rx - 128), y = fpview_axis(128 - (int)g_ry);
    if (g_view_forced == 2) {
        const float lx = psp_read_f32(px), ly = psp_read_f32(py);
        if (lx * lx + ly * ly >= x * x + y * y) return;
    }
    psp_write_f32(px, x);
    psp_write_f32(py, y);
    if (!n_view++ && g_log) g_log("[fp] the right stick turns a model view (Square + stick)");
}

int fpview_view_active(void) {
    const uint64_t f = psp_display_flips() + 1;
    const int on = g_view_flip && f - g_view_flip <= 2;
    static int told;
    if (told && !on && g_log) g_log("[fp] the model view is off");
    told = on;
    return on;
}

void fpview_press(void) {
    fpview_req_press(&g_req, psp_sched_vblank_count());
    if (g_log) g_log("[fp] first-person button pressed");
}

void fpview_right_stick(uint8_t x, uint8_t y) {
    g_rx = x; g_ry = y;
    if (g_fp_chr && !(psp_read32(g_fp_chr + O_CHR_FLAGS) & CHR_FLAG_FP)) {   /* once a frame: the game ended it */
        g_fp_chr = 0;
        if (g_log) g_log("[fp] the game left first person");
    }
}

void fpview_init(fpview_log_fn log) {
    g_log = log;
    if (g_installed) return;
    memset(&g_req, 0, sizeof g_req);
    psp_hook_set(FN_FP_COMBO, hook_fp_combo);
    psp_hook_set(FN_CHR_FLAGS, hook_chr_flags);
    psp_hook_set(FN_ACTION_HELD, hook_action_held);
    psp_hook_set(FN_STICK_READ, hook_stick_read);
    g_installed = 1;
}
