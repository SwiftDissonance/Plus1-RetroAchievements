/* The server's rates in the game (docs/protocol.md 4.7).
 *
 * Each rate is applied where the game hands the value over, so each gain is scaled once, on the
 * game that receives it. While not connected (or with a rate of 1) the game's own value passes
 * unchanged. The places were traced with our own tools (gametrace, the game's generated code):
 *
 *   experience  0x0882F86C  a character's "add experience" (a0 = the character, a1 = the amount):
 *                           the kill's experience arrives here as command 4 of the character's
 *                           command handler (0x088696D4, called by 0x0886958C); it adds a1 to the
 *                           record's +240 and caps it. [traced: one kill gave a1 = 7 and the
 *                           Stats screen went 31872 -> 31879; rates-drops, 2026-12-17]
 *   drops, rares 0x08ABD6B4  an enemy's drop roll (a0 = the area's drop owner, a2 = the dead enemy),
 *                           called from the enemy's death (0x0886CC04). It finds the enemy's row
 *                           in the drop table (owner+312 -> {u16 rows at +2, rows at [+8]}, 42-byte
 *                           rows, byte 0 = the enemy's type, matched with the word at enemy+0) and
 *                           rolls a number below 50,000 (0x0881FA50) against the row's u16
 *                           thresholds: first the rare items (+8 .. +16), then what kind of drop
 *                           (+2: an item from the area's list, +4: the enemy's own item, +6:
 *                           meseta; none passing: no drop). The thresholds are scaled for the
 *                           length of the call (at most 50,000) and put back after. [traced:
 *                           window 217 of the trace run, kill at vblank 78, the item made at 79]
 *   meseta      the same roll: it writes the drop's item code at a1+4 and returns how many. For
 *                           meseta (the game's own test, 0x08821534: code byte 0 is 0x12) that is
 *                           the amount, rolled from the row's +18 .. +20; its caller (0x0886CC04)
 *                           caps it at 0xFFFFFF and puts it on the floor item. Scaling the return
 *                           makes the floor amount, the pickup and the total agree, and leaves shop
 *                           sales alone. (The pickup adds through 0x0882F550 "add meseta", from
 *                           0x08D0D964/0x08D0DAC8; scaling there instead showed the unscaled amount
 *                           on screen: it showed 38 while 380 was added.)
 *   type points 0x088303E4  "add type points" (a0 = the character, a1 = the amount): adds a1 to the
 *                           current type's 24-bit points (the type byte at +130 picks the entry),
 *                           capped. Scaled only from the mission results, its callers 0x08809B98
 *                           (the amount in s1, which the results go on using) and 0x08809F98 (the
 *                           amount also in s3, stored for display): after the call that register
 *                           gets the scaled amount too. Its third caller (0x0895B8D0, next to an
 *                           "add meseta") is a reward that is not a clear: left alone. [traced: a
 *                           clear of Undersea Ruins, rank S, "Earned 23 type points"; the points
 *                           went 515 -> 538 in game-trace window 287, where 0x088303E4 got 23.
 *                           0x088E5030, tried first, was a false lead.]
 *
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"
#include "oc_client.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>

#include <stdint.h>

#include <psprecomp/mem.h>

#define FN_ADD_EXP    0x0882F86Cu
#define FN_DROP_ROLL  0x08ABD6B4u
#define FN_ADD_TP     0x088303E4u
#define RA_RESULTS_1  0x08809BA0u   /* 0x08809B98's return: the amount in s1 */
#define RA_RESULTS_2  0x08809FA0u   /* 0x08809F98's return: the amount in s3 */
#define MESETA_CODE   0x12u
#define MESETA_MAX    0xFFFFFFu
#define ROLL_MAX      50000u

/* v x rate (thousandths), rounded, kept within 0 .. 2^31 - 1. */
static uint32_t scaled(uint32_t v, uint32_t rate) {
    const uint64_t r = ((uint64_t)v * rate + 500u) / 1000u;
    return r > 0x7FFFFFFFu ? 0x7FFFFFFFu : (uint32_t)r;
}

static void hook_add_exp(void (*original)(void)) {
    const uint32_t rate = oc_rate(OC_RATE_EXP);
    const int32_t amount = (int32_t)psp_cpu.r[PSP_REG_A1];
    if (rate != 1000u && amount > 0) {
        const uint32_t now = scaled((uint32_t)amount, rate);
        online_log("rates: experience %d -> %u (x%.3g)", amount, now, rate / 1000.0);
        psp_cpu.r[PSP_REG_A1] = now;
    }
    original();
}

static int ram_ok(uint32_t a) { return a >= 0x08000000u && a < 0x0A000000u; }

static uint16_t scale16(uint16_t t, uint32_t rate) {
    const uint32_t v = scaled(t, rate);
    return (uint16_t)(v > ROLL_MAX ? ROLL_MAX : v);
}

/* What the roll gave (the item list and the spawner use these codes): the 4 code bytes in order. */
static void log_roll(uint32_t out) {
    const int32_t n = (int32_t)psp_cpu.r[PSP_REG_V0];
    if (n <= 0 || !ram_ok(out)) return;
    online_log("drop roll: item %02X%02X%02X%02X, %d", psp_read8(out + 4u), psp_read8(out + 5u), psp_read8(out + 6u),
               psp_read8(out + 7u), n);
}

/* After the drop roll: a meseta drop's amount (the return value) times the meseta rate. */
static void meseta_after(uint32_t out, uint32_t rate) {
    const int32_t n = (int32_t)psp_cpu.r[PSP_REG_V0];
    if (rate == 1000u || n <= 0 || !ram_ok(out) || psp_read8(out + 4u) != MESETA_CODE) return;
    uint32_t now = scaled((uint32_t)n, rate);
    if (now > MESETA_MAX) now = MESETA_MAX;
    online_log("rates: meseta drop %d -> %u (x%.3g)", n, now, rate / 1000.0);
    psp_cpu.r[PSP_REG_V0] = now;
}

static void hook_drop_roll(void (*original)(void)) {
    if (online_drops_forced(psp_cpu.r[PSP_REG_A1])) return;   /* an admin's drop: no roll */
    const uint32_t drop = oc_rate(OC_RATE_DROP), rare = oc_rate(OC_RATE_RARE), meseta = oc_rate(OC_RATE_MESETA);
    const uint32_t owner = psp_cpu.r[PSP_REG_A0], out = psp_cpu.r[PSP_REG_A1], enemy = psp_cpu.r[PSP_REG_A2];
    if ((drop == 1000u && rare == 1000u) || !ram_ok(owner) || !ram_ok(enemy)) { original(); log_roll(out); meseta_after(out, meseta); return; }
    const uint32_t tab = psp_read32(owner + 312u);
    const uint32_t rows = ram_ok(tab) ? psp_read32(tab + 8u) : 0, n = ram_ok(tab) ? psp_read16(tab + 2u) : 0;
    const uint32_t type = psp_read32(enemy);
    uint32_t row = 0;
    for (uint32_t i = 0; ram_ok(rows) && i < n && i < 1024u; i++)
        if (psp_read8(rows + 42u * i) == type) { row = rows + 42u * i; break; }
    if (!row) { original(); log_roll(out); meseta_after(out, meseta); return; }
    uint16_t was[8];   /* +2 +4 +6 (the kinds of drop), +8 .. +16 (the rare items) */
    for (int i = 0; i < 8; i++) {
        was[i] = psp_read16(row + 2u + 2u * (uint32_t)i);
        psp_write16(row + 2u + 2u * (uint32_t)i, scale16(was[i], i < 3 ? drop : rare));
    }
    online_log("rates: drop roll, enemy type %u: kinds %u/%u/%u -> %u/%u/%u (x%.3g), rares %u/%u/%u/%u/%u (x%.3g) of %u",
               type, was[0], was[1], was[2], psp_read16(row + 2u), psp_read16(row + 4u), psp_read16(row + 6u), drop / 1000.0,
               was[3], was[4], was[5], was[6], was[7], rare / 1000.0, ROLL_MAX);
    original();
    for (int i = 0; i < 8; i++) psp_write16(row + 2u + 2u * (uint32_t)i, was[i]);
    log_roll(out);
    meseta_after(out, meseta);
}

static void hook_add_type_points(void (*original)(void)) {
    const uint32_t rate = oc_rate(OC_RATE_TYPE), ra = psp_cpu.r[PSP_REG_RA];
    const int32_t amount = (int32_t)psp_cpu.r[PSP_REG_A1];
    if (rate == 1000u || amount <= 0 || (ra != RA_RESULTS_1 && ra != RA_RESULTS_2)) { original(); return; }
    uint32_t now = scaled((uint32_t)amount, rate);
    if (now > 0x00FFFFFFu) now = 0x00FFFFFFu;
    online_log("rates: type points %d -> %u (x%.3g)", amount, now, rate / 1000.0);
    psp_cpu.r[PSP_REG_A1] = now;
    original();
    const int reg = ra == RA_RESULTS_1 ? PSP_REG_S1 : PSP_REG_S3;
    if (psp_cpu.r[reg] == (uint32_t)amount) psp_cpu.r[reg] = now;
}

int online_rates_changed(void) {
    for (int i = 0; i < OC_RATES; i++) if (oc_rate(i) != 1000u) return 1;
    return 0;
}

void online_rates_hooks(void) {
    psp_hook_set(FN_ADD_TP, hook_add_type_points);
    psp_hook_set(FN_ADD_EXP, hook_add_exp);
    psp_hook_set(FN_DROP_ROLL, hook_drop_roll);
}
