/* Smoother remote movement: a walking player's position is sent when
 * the watchers' view has drifted from it, not only every 0.75 s, and the watcher is pulled towards
 * the true position the update carries.
 *
 * What the game does (traced from the generated code, and checked in
 * the movement session's first run, 2026-12-17):
 *
 *   0x08A2FD4C  the player's walk sync in the lobby and the field, every frame (a0 = the
 *               character; called from 0x08A2EBD8). Stopped: it sends the walk's stop (16 bytes,
 *               the true position) through 0x08A25924. Walking: when the countdown at +1952 has
 *               run out it reloads it from +1948 (45: 0.75 s) and calls the move send.
 *               (0x0892EE3C has the same shape for another kind of character; it never ran in
 *               the lobby run.)
 *   0x08A25B94  the move send (a0 = the character, a2 = &A, a3 = &B): A = the position now,
 *               B = a short guess ahead along the heading (about 9 units in the lobby). The
 *               countdown gives one every 0.25 s, but 0x08A2BBB4 lets only every 3rd (the counter
 *               at +1972, 3 from 0x08A3C128) go to the network: 0.75 s; the others only update our
 *               own session. [second run: of 251 move updates, 83 datagrams.] To every
 *               other member: the 20-byte datagram {id, time, 3, action, speed, heading, A.x,
 *               A.z, B.x, B.z} (whole units).
 *   0x08A3C8EC  the watcher applies the rebuilt 84-byte command (a0; A at +40/+48, B at +52/+60)
 *               to the remote character through 0x08A3855C, which calls 0x08A3C1D8: in a moving
 *               state (0x08A3C16C gives n >= 2; 3 in the run) it makes the target
 *               A + n x (B - A) and then OVERWRITES A with the character's shown position. So
 *   0x08A38404  (a0 = the character, a1 = the start, a2 = the target) gets the shown position as
 *               its start: the 60-unit "jump" goes nowhere, and the per-frame walker (0x08A46A..)
 *               only steers from where the character is shown towards the target at the sent
 *               speed. While walking, the true position is never used; only the stop puts the
 *               character right. [run: datagram A = (8, 52), B = (8, 61) arrived as start = the
 *               shown (0, 43), target = (8, 79).]
 *
 * The fix:
 *   - the sender (hook on both walk syncs) runs the watcher's own walk: a shown position stepping
 *     towards A + 3 (B - A) at the player's speed, pulled towards A at each update as below. When
 *     the real position is more than movement_drift units from it, or the walk has turned more
 *     than movement_turn degrees since the last update, it empties the game's countdown so the
 *     game sends its own update now, and sets the every-3rd counter so it goes on the network (a
 *     walk's first update too: otherwise the watcher sees a walk start up to 0.75 s late): at
 *     most movement_max_rate a second (and the server's
 *     MOVEMENT limit); the game's 0.75 s stays the longest gap;
 *   - the watcher (hook on 0x08A3C8EC and 0x08A38404) keeps the update's true A, advances it by
 *     the delay (about our round trip to the server: two legs of half a round trip) at the walk's
 *     velocity from the last two updates, and moves the shown position movement_correct percent
 *     of the way there, spread over the next 6 frames (at most 0.5 units a frame, well under a
 *     walk's step), not when it is 60 or more away (the game's own handling). With updates every
 *     0.1 s this removes a growing offset without a visible hop.
 * movement_updates=off is the game's own behaviour on both sides.
 *
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"
#include "oc_client.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define FN_WALK_SYNC   0x08A2FD4Cu   /* the lobby's and the field's */
#define FN_WALK_SYNC_B 0x0892EE3Cu   /* another kind of character's */
#define FN_MOVE_SEND   0x08A25B94u
#define FN_MOVE_CMD    0x08A3C8ECu
#define FN_MOVE_APPLY  0x08A38404u

#define O_POS        304u    /* x, y, z floats */
#define O_COUNTDOWN  1952u
#define O_EVERY_NTH  1972u   /* 0x08A2BBB4: a datagram only every 3rd move update (0x08A3C128 gives 3) */
#define SNAP_UNITS   60.0f   /* the watcher's jump distance (0x08E33D50) */
#define GAME_AHEAD   3       /* the game's watcher target: A + 3 (B - A); also its every-3rd send */
#define AIM_CAP      58.0f   /* a lengthened target stays this close: under the game's 60-unit test */

static struct {
    int on;
    int max_rate;      /* updates a second */
    float drift;       /* units */
    float turn;        /* degrees */
    int stop_hold;     /* ms */
    int correct;       /* percent */
    int aim;           /* the watcher's target: A + aim (B - A) */
} g_cfg = { 1, 10, 3.0f, 10.0f, 150, 30, 6 };

void online_move_config(int on, int max_rate, float drift, float turn, int stop_hold_ms, int correct_pct, int aim) {
    g_cfg.aim = aim < 3 ? 3 : aim > 8 ? 8 : aim;
    g_cfg.on = on;
    g_cfg.stop_hold = stop_hold_ms < 0 ? 0 : stop_hold_ms > 500 ? 500 : stop_hold_ms;
    g_cfg.max_rate = max_rate < 2 ? 2 : max_rate > 30 ? 30 : max_rate;
    g_cfg.drift = drift < 0.5f ? 0.5f : drift > 50.0f ? 50.0f : drift;
    g_cfg.turn = turn < 1.0f ? 1.0f : turn > 90.0f ? 90.0f : turn;
    g_cfg.correct = correct_pct < 0 ? 0 : correct_pct > 100 ? 100 : correct_pct;
}

uint32_t online_move_stop_hold_ms(void) { return g_cfg.on ? (uint32_t)g_cfg.stop_hold : 0u; }

/* ---- The sender --------------------------------------------------------------------------- */

static uint32_t g_local;        /* our character (the one whose walk sync sends) */
static uint32_t g_in_sync;      /* the character in its walk sync now */
static int g_have;              /* the watcher model below is live */
static uint64_t g_last_us;      /* the last update's time */
static float g_sx, g_sz;        /* the watcher's shown position, as we model it */
static float g_tx, g_tz;        /* its target */
static float g_dir;             /* the last update's direction of walk, radians */
static uint64_t g_frame_us;     /* the previous frame of our walk sync */
static float g_px, g_pz;        /* our position then */
static float g_speed;           /* units a second, measured */
static float g_vdir;            /* this frame's direction of walk */
static int g_vok;
static const char *g_reason = "interval";
static float g_reason_v;
static unsigned g_sent, g_net, g_forced, g_got;

static int ram_ok(uint32_t a) { return a >= 0x08000000u && a < 0x0A000000u; }

static int max_rate(void) {
    const int s = (int)oc_move_rate();
    return s > 0 && s < g_cfg.max_rate ? s : g_cfg.max_rate;
}

static float angle_diff_deg(float a, float b) {
    float d = fmodf(a - b, 6.2831853f);
    if (d > 3.1415927f) d -= 6.2831853f;
    if (d < -3.1415927f) d += 6.2831853f;
    return fabsf(d) * 57.29578f;
}

/* Every frame of our walk: measure the walk, step the watcher model, decide. */
static void before_sync(uint32_t obj) {
    const uint64_t now = psp_sched_now_us();
    const float x = psp_read_f32(obj + O_POS), z = psp_read_f32(obj + O_POS + 8u);
    if (g_frame_us && now > g_frame_us && now - g_frame_us < 200000u) {
        const float dt = (float)(now - g_frame_us) / 1e6f, dx = x - g_px, dz = z - g_pz;
        const float d = sqrtf(dx * dx + dz * dz);
        g_vok = d > 0.05f;
        if (g_vok) { g_speed = d / dt; g_vdir = atan2f(dz, dx); }
        if (g_have) {   /* the watcher walks towards its target at the player's speed */
            const float ex = g_tx - g_sx, ez = g_tz - g_sz, e = sqrtf(ex * ex + ez * ez), step = g_speed * dt;
            if (e <= step) { g_sx = g_tx; g_sz = g_tz; }
            else if (e > 0.0f) { g_sx += ex / e * step; g_sz += ez / e * step; }
        }
    }
    g_frame_us = now;
    g_px = x;
    g_pz = z;
    g_reason = "interval";
    g_reason_v = 0.0f;
    if (!g_cfg.on || !g_have || obj != g_local || (int32_t)psp_read32(obj + O_COUNTDOWN) <= 0) return;
    const uint64_t gap = now - g_last_us;
    if (gap > 1500000u) { g_have = 0; return; }   /* stale: a new walk starts from the game's own update */
    if (gap * (uint64_t)max_rate() < 1000000u) return;
    const float dx = x - g_sx, dz = z - g_sz, drift = sqrtf(dx * dx + dz * dz);
    const float turn = g_vok ? angle_diff_deg(g_vdir, g_dir) : 0.0f;
    if (drift > g_cfg.drift || turn > g_cfg.turn) {
        g_reason = drift > g_cfg.drift ? "drift" : "turn";
        g_reason_v = drift > g_cfg.drift ? drift : turn;
        psp_write32(obj + O_COUNTDOWN, 0);   /* the game sends its own update this frame */
    }
}

static void hook_walk_sync(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[PSP_REG_A0];
    static int told;
    if (!told) {
        told = 1;
        online_log("move: updates %s (at most %d a second, server's limit %u, drift %.1f units, turn %.0f degrees, "
                   "stop hold %d ms, watcher correction %d%%, aim %dx); hookable %d/%d/%d/%d",
                   g_cfg.on ? "when needed" : "the game's own (every 0.75 s)", g_cfg.max_rate, oc_move_rate(), (double)g_cfg.drift,
                   (double)g_cfg.turn, g_cfg.stop_hold, g_cfg.correct, g_cfg.aim, psp_hook_hookable(FN_WALK_SYNC),
                   psp_hook_hookable(FN_MOVE_SEND), psp_hook_hookable(FN_MOVE_CMD), psp_hook_hookable(FN_MOVE_APPLY));
    }
    if (ram_ok(obj) && (obj == g_local || !g_local)) before_sync(obj);
    g_in_sync = obj;
    original();
    g_in_sync = 0;
}

static void hook_move_send(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[PSP_REG_A0], pa = psp_cpu.r[PSP_REG_A2], pb = psp_cpu.r[PSP_REG_A3];
    if (obj && obj == g_in_sync && ram_ok(pa) && ram_ok(pb)) {
        const uint64_t now = psp_sched_now_us();
        const float ax = psp_read_f32(pa), az = psp_read_f32(pa + 8u), bx = psp_read_f32(pb), bz = psp_read_f32(pb + 8u);
        const int fresh = obj != g_local || !g_have;
        /* The game puts only every 3rd move update on the network (0x08A2BBB4; the others stay
         * on our own session). Ours and a walk's first go out at once: the counter is set past
         * the end. */
        const int ours = g_cfg.on && (fresh || g_reason[0] != 'i');
        if (ours) psp_write32(obj + O_EVERY_NTH, 0x10000u);
        const int net = ours || (int32_t)psp_read32(obj + O_EVERY_NTH) + 1 >= GAME_AHEAD;
        g_sent++;
        if (net) {   /* the watchers get this one: the model follows them */
            const uint64_t gap = g_have ? now - g_last_us : 0;
            if (fresh) { g_sx = ax; g_sz = az; }   /* a new walk: the watcher starts at A */
            const float before = sqrtf((ax - g_sx) * (ax - g_sx) + (az - g_sz) * (az - g_sz));
            if (g_cfg.on && g_cfg.correct && before < SNAP_UNITS) {   /* the watcher's pull towards A */
                g_sx += (ax - g_sx) * (float)g_cfg.correct / 100.0f;
                g_sz += (az - g_sz) * (float)g_cfg.correct / 100.0f;
            }
            g_local = obj;
            const float aim = g_cfg.on ? (float)g_cfg.aim : (float)GAME_AHEAD;
            g_tx = ax + aim * (bx - ax);
            g_tz = az + aim * (bz - az);
            {   /* as the watcher caps it */
                const float ex = g_tx - g_sx, ez = g_tz - g_sz, e = sqrtf(ex * ex + ez * ez);
                const float ox = ax + GAME_AHEAD * (bx - ax) - g_sx, oz = az + GAME_AHEAD * (bz - az) - g_sz;
                if (aim > GAME_AHEAD && e > AIM_CAP && sqrtf(ox * ox + oz * oz) <= SNAP_UNITS) {
                    g_tx = g_sx + ex * AIM_CAP / e;
                    g_tz = g_sz + ez * AIM_CAP / e;
                }
            }
            if (bx != ax || bz != az) g_dir = atan2f(bz - az, bx - ax);
            g_last_us = now;
            g_have = 1;
            g_net++;
            if (ours && !fresh) g_forced++;
            if (g_net <= 6000u)
                online_log("move: sent #%u t=%.3f s gap %u ms (%s%s%.1f) A=(%.1f, %.1f) B=(%.1f, %.1f) speed %.0f/s, watcher "
                           "modelled %.1f off; %u of %u sent early (%u move updates in all)",
                           g_net, (double)now / 1e6, (unsigned)(gap / 1000u), fresh ? "walk start" : g_reason,
                           fresh || g_reason[0] == 'i' ? "" : " ", fresh ? 0.0 : (double)g_reason_v, (double)ax, (double)az,
                           (double)bx, (double)bz, (double)g_speed, (double)before, g_forced, g_net, g_sent);
        }
    }
    original();
}

/* ---- The watcher -------------------------------------------------------------------------- */

static int g_in_cmd;            /* inside a remote move command */
static float g_ax, g_az;        /* its true A */

/* A correction in progress per remote character: spread over the frames until the next update,
 * at most PULL_CAP units a frame, so it never shows as a hop. */
#define CHARS 16
#define PULL_FRAMES 6
#define PULL_CAP 0.5f
static struct {
    uint32_t obj;
    float lx, lz;               /* the last true A, for the walk's velocity */
    uint64_t lt;
    float ox, oz;               /* the correction still to add, units a frame */
    int frames;
} g_rc[CHARS];

static int rc_slot(uint32_t obj) {
    int old = 0;
    for (int i = 0; i < CHARS; i++) {
        if (g_rc[i].obj == obj) return i;
        if (g_rc[i].lt < g_rc[old].lt) old = i;
    }
    g_rc[old].obj = obj;
    g_rc[old].lt = 0;
    g_rc[old].frames = 0;
    return old;
}

static void hook_move_cmd(void (*original)(void)) {
    const uint32_t cmd = psp_cpu.r[PSP_REG_A0];
    const int ok = ram_ok(cmd);
    if (ok) { g_ax = psp_read_f32(cmd + 40u); g_az = psp_read_f32(cmd + 48u); }
    g_in_cmd = ok;
    original();
    g_in_cmd = 0;
}

static void hook_move_apply(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[PSP_REG_A0], pt = psp_cpu.r[PSP_REG_A2];
    if (g_in_cmd && obj && obj != g_local && ram_ok(obj) && ram_ok(pt)) {
        const uint64_t now = psp_sched_now_us();
        const int k = rc_slot(obj);
        /* A is where the sender was when it sent: advance it by the delay (the two legs through
         * the server, each about half a round trip: about our own round trip) at the walk's
         * velocity from the last two updates. */
        float vx = 0.0f, vz = 0.0f;
        if (g_rc[k].lt && now > g_rc[k].lt && now - g_rc[k].lt < 1000000u) {
            const float dt = (float)(now - g_rc[k].lt) / 1e6f;
            vx = (g_ax - g_rc[k].lx) / dt;
            vz = (g_az - g_rc[k].lz) / dt;
        }
        g_rc[k].lx = g_ax;
        g_rc[k].lz = g_az;
        g_rc[k].lt = now;
        const uint32_t delay_ms = oc_rtt_ms();
        const float d = (float)delay_ms / 1000.0f;
        const float tx = g_ax + vx * d, tz = g_az + vz * d;   /* where the sender is now, about */
        const float sx = psp_read_f32(obj + O_POS), sz = psp_read_f32(obj + O_POS + 8u);
        /* The game's target is A + 3 (B - A) (made from the true A); ours reaches further, so a
         * straight walk lasts until the game's own next update (0.75 s). Capped at AIM_CAP from
         * the shown position, so it never passes the game's 60-unit test when the game's did not. */
        if (g_cfg.on && g_cfg.aim > GAME_AHEAD) {
            const float gtx = psp_read_f32(pt), gtz = psp_read_f32(pt + 8u);
            float nx = g_ax + (gtx - g_ax) * (float)g_cfg.aim / GAME_AHEAD, nz = g_az + (gtz - g_az) * (float)g_cfg.aim / GAME_AHEAD;
            const float ex = nx - sx, ez = nz - sz, e = sqrtf(ex * ex + ez * ez);
            const float og = sqrtf((gtx - sx) * (gtx - sx) + (gtz - sz) * (gtz - sz));
            if (og <= SNAP_UNITS) {
                if (e > AIM_CAP) { nx = sx + ex * AIM_CAP / e; nz = sz + ez * AIM_CAP / e; }
                psp_write_f32(pt, nx);
                psp_write_f32(pt + 8u, nz);
            }
        }
        const float err = sqrtf((sx - tx) * (sx - tx) + (sz - tz) * (sz - tz));
        g_rc[k].frames = 0;
        if (g_cfg.on && g_cfg.correct && err > 0.01f && err < SNAP_UNITS) {
            g_rc[k].ox = (tx - sx) * (float)g_cfg.correct / 100.0f / PULL_FRAMES;
            g_rc[k].oz = (tz - sz) * (float)g_cfg.correct / 100.0f / PULL_FRAMES;
            const float m = sqrtf(g_rc[k].ox * g_rc[k].ox + g_rc[k].oz * g_rc[k].oz);
            if (m > PULL_CAP) { g_rc[k].ox *= PULL_CAP / m; g_rc[k].oz *= PULL_CAP / m; }
            g_rc[k].frames = PULL_FRAMES;
        }
        g_got++;
        if (g_got <= 6000u) {
            const float gx = psp_read_f32(pt), gz = psp_read_f32(pt + 8u);
            online_log("move: got #%u t=%.3f s true A=(%.1f, %.1f) delay %u ms -> (%.1f, %.1f) shown=(%.1f, %.1f) off %.1f, "
                       "pulling %.2f a frame for %d frames; target=(%.1f, %.1f)%s",
                       g_got, (double)now / 1e6, (double)g_ax, (double)g_az, delay_ms, (double)tx, (double)tz, (double)sx,
                       (double)sz, (double)err, (double)sqrtf(g_rc[k].ox * g_rc[k].ox + g_rc[k].oz * g_rc[k].oz) * (g_rc[k].frames > 0),
                       g_rc[k].frames, (double)gx, (double)gz,
                       sqrtf((gx - sx) * (gx - sx) + (gz - sz) * (gz - sz)) > SNAP_UNITS ? ", over 60 (the game's own jump test)" : "");
        }
    }
    original();
}

/* Every vblank (game thread, between frames): one frame's share of each correction. */
void online_move_vblank(void) {
    const uint64_t now = psp_sched_now_us();
    for (int i = 0; i < CHARS; i++) {
        if (g_rc[i].frames <= 0) continue;
        const uint32_t obj = g_rc[i].obj;
        if (!ram_ok(obj) || now - g_rc[i].lt > 500000u) { g_rc[i].frames = 0; continue; }   /* gone or stale */
        psp_write_f32(obj + O_POS, psp_read_f32(obj + O_POS) + g_rc[i].ox);
        psp_write_f32(obj + O_POS + 8u, psp_read_f32(obj + O_POS + 8u) + g_rc[i].oz);
        g_rc[i].frames--;
    }
}

/* Our character (the one whose walk the game sends), 0 until it has walked once. */
uint32_t online_move_local(void) { return g_local; }

void online_move_hooks(void) {
    psp_hook_set(FN_WALK_SYNC, hook_walk_sync);
    psp_hook_set(FN_WALK_SYNC_B, hook_walk_sync);
    psp_hook_set(FN_MOVE_SEND, hook_move_send);
    psp_hook_set(FN_MOVE_CMD, hook_move_cmd);
    psp_hook_set(FN_MOVE_APPLY, hook_move_apply);
}
