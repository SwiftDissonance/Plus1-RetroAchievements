/* The item spawner, the game's side (docs/protocol.md 4.12).
 *
 * An admin's DROP is made with the game's own enemy drop, so the item is normal in every way and a
 * party sees it like any drop. Traced with our own tools (gametrace, one kill and one pickup by the
 * user, drops session 2026-12-17):
 *
 *   0x0886C91C  an enemy's drop (called from the enemy's death 0x088630CC): a0 = the field's drop
 *               manager, a1 = the enemy's type, a2 = 1, a3 = 0x1FA4 in every kill seen (a value from
 *               the enemy's spawn record, 0x088339C8 +22; kept as seen), t0 = a byte for the drop
 *               message (0), t1 = a byte (0), f12/f13/f14 = x, y, z, f15/f16 = factors for the roll.
 *               It calls 0x0886CA60, which rolls through the drop owner's vtable +8 (0x08ABD6B4, the
 *               roll the rates already hook: it writes the item's 4 code bytes at a1+4 and returns
 *               how many), scatters the drop near the position and posts the game's 52-byte drop
 *               message (types 10/16/3, the item at +28) through the manager's vtable +80 ->
 *               +40 = 0x08A72950 -> 0x08A67960: the same way a kill's drop reaches the party.
 *   0x08ED5A2C  the drop manager (the same object for every kill; also read by 0x08A72AA8,
 *               which is NOT called every frame: a first try hooked it and the drop waited).
 *   character   +304/+308/+312: x, y, z floats (online_move.c).
 *
 *   0x0885ECA8  runs once a frame in a mission only (a2 = the drop manager; seen in every mission
 *               window of the trace, never in the city). Our walk sync was tried too: it runs only
 *               while walking.
 *
 * So: when a DROP is waiting, the next 0x0885ECA8 calls 0x0886C91C at our position,
 * and the roll's hook gives the admin's item (count 1) instead of rolling. The server only asks a
 * player who is in a party's mission ("not in a field" otherwise); here the drop is refused when
 * the manager or our character is not there.
 *
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"
#include "oc_client.h"

#include "proto.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FN_ENEMY_DROP 0x0886C91Cu
#define G_DROP_MGR    0x08ED5A2Cu
#define O_POS         304u
#define SPAWN_A3      0x1FA4u

#define FN_MISSION_FRAME 0x0885ECA8u   /* once a frame in a mission only (a2 = the drop manager) */

/* The last real enemy drop's arguments in this field (the admin's drop copies them). */
static struct { int have; uint32_t mgr, a1, a2, a3, t0, t1; float f15, f16; } g_last;

static int g_force;            /* 1: the next roll gives g_code */
static uint32_t g_code;
static int g_used;             /* the roll was asked (and answered with our item) */

/* the PSP's main memory: the game also loads files below 0x08800000 (the drop tables sit at 0x0851xxxx) */
static int ram_ok(uint32_t a) { return a >= 0x08000000u && a < 0x0A000000u; }

int online_drops_forced(uint32_t out) {
    if (!g_force) return 0;
    g_force = 0;
    g_used = 1;
    if (!ram_ok(out)) { psp_cpu.r[PSP_REG_V0] = 0; return 1; }
    for (uint32_t i = 0; i < 4; i++) psp_write8(out + 4u + i, (uint8_t)(g_code >> (24u - 8u * i)));
    psp_cpu.r[PSP_REG_V0] = 1;
    return 1;
}

/* Call a game function with integer and float arguments, as the game's own code would. */
static void call_drop(uint32_t mgr, float x, float y, float z) {
    psp_cpu_state saved = psp_cpu;
    const int same = g_last.have && g_last.mgr == mgr;
    psp_cpu.r[PSP_REG_A0] = mgr;
    psp_cpu.r[PSP_REG_A1] = same ? g_last.a1 : 0;
    psp_cpu.r[PSP_REG_A2] = same ? g_last.a2 : 1;
    psp_cpu.r[PSP_REG_A3] = same ? g_last.a3 : SPAWN_A3;
    psp_cpu.r[PSP_REG_T0] = same ? g_last.t0 : 0;
    psp_cpu.r[PSP_REG_T1] = same ? g_last.t1 : 0;
    psp_cpu.f[12] = x;
    psp_cpu.f[13] = y;
    psp_cpu.f[14] = z;
    psp_cpu.f[15] = same ? g_last.f15 : 1.0f;
    psp_cpu.f[16] = same ? g_last.f16 : 1.0f;
    online_log("drop: calling the game's drop with %s a1 %X a2 %X a3 %X t0 %X t1 %X f15 %g f16 %g", same ? "the last kill's" : "default",
               psp_cpu.r[PSP_REG_A1], psp_cpu.r[PSP_REG_A2], psp_cpu.r[PSP_REG_A3], psp_cpu.r[PSP_REG_T0], psp_cpu.r[PSP_REG_T1],
               (double)psp_cpu.f[15], (double)psp_cpu.f[16]);
    psp_cpu.r[PSP_REG_RA] = 0;
    psp_cpu.r[PSP_REG_SP] = (psp_cpu.r[PSP_REG_SP] - 0x200u) & ~15u;
    psp_dispatch(FN_ENEMY_DROP);
    psp_cpu = saved;
}

static void spawn(uint32_t req, uint32_t code, uint32_t frame_mgr) {
    /* The object this mission's drops go through: 0x0885ECA8's a2 (run 3: a kill dropped through
     * another object than the one at 0x08ED5A2C, and a drop through that global's could not be
     * picked up). */
    const uint32_t global = psp_read32(G_DROP_MGR), me = online_move_local();
    const uint32_t mgr = ram_ok(frame_mgr) ? frame_mgr : global;
    online_log("drop #%u: through %08X (the mission's %08X, the last kill's %08X, the global %08X)", req, mgr, frame_mgr,
               g_last.have ? g_last.mgr : 0, global);
    if (!ram_ok(mgr) || !ram_ok(psp_read32(mgr))) { online_log("drop #%u: item %08X refused: no drop manager (not in a field)", req, code); oc_drop_answer(req, PO_DROP_NOT_FIELD, "no field here"); return; }
    if (!ram_ok(me)) { online_log("drop #%u: item %08X refused: our character is not known yet", req, code); oc_drop_answer(req, PO_DROP_NOT_FIELD, "walk a step first"); return; }
    const float x = psp_read_f32(me + O_POS), y = psp_read_f32(me + O_POS + 4u), z = psp_read_f32(me + O_POS + 8u);
    g_code = code;
    g_force = 1;
    g_used = 0;
    call_drop(mgr, x, y, z);
    const int used = g_used;
    g_force = 0;
    online_log("drop #%u: item %08X at (%.1f, %.1f, %.1f): %s", req, code, (double)x, (double)y, (double)z,
               used ? "made by the game's drop" : "the game's drop did not roll");
    oc_drop_answer(req, used ? PO_DROP_DONE : PO_DROP_FAILED, used ? "" : "the game's drop code did not run here");
}

static int g_in_ours;

/* A real enemy drop: remember its arguments (and log them: the spawner's run compares). */
static void hook_enemy_drop(void (*original)(void)) {
    if (!g_in_ours) {
        g_last.have = 1;
        g_last.mgr = psp_cpu.r[PSP_REG_A0];
        g_last.a1 = psp_cpu.r[PSP_REG_A1];
        g_last.a2 = psp_cpu.r[PSP_REG_A2];
        g_last.a3 = psp_cpu.r[PSP_REG_A3];
        g_last.t0 = psp_cpu.r[PSP_REG_T0];
        g_last.t1 = psp_cpu.r[PSP_REG_T1];
        g_last.f15 = psp_cpu.f[15];
        g_last.f16 = psp_cpu.f[16];
        online_log("drop: a kill's drop: mgr %08X a1 %X a2 %X a3 %X t0 %X t1 %X at (%.1f, %.1f, %.1f) f15 %g f16 %g", g_last.mgr,
                   g_last.a1, g_last.a2, g_last.a3, g_last.t0, g_last.t1, (double)psp_cpu.f[12], (double)psp_cpu.f[13],
                   (double)psp_cpu.f[14], (double)g_last.f15, (double)g_last.f16);
    }
    original();
}

static void hook_mission_frame(void (*original)(void)) {
    const uint32_t mgr = psp_cpu.r[PSP_REG_A2];
    original();
    uint32_t req, code;
    if (oc_drop_take(&req, &code)) { g_in_ours = 1; spawn(req, code, mgr); g_in_ours = 0; }
}

static void hook_drop_owner(void (*original)(void));

void online_drops_hooks(void) {
    psp_hook_set(FN_MISSION_FRAME, hook_mission_frame);
    psp_hook_set(FN_ENEMY_DROP, hook_enemy_drop);
    psp_hook_set(0x08ABD5ACu, hook_drop_owner);
}

/* ---- The server's drop tables (docs/protocol.md 4.13; server/src/droptables.c) ----
 *
 *   0x08ABD5AC  the drop owner's update (a0 = the owner, the object whose +312 the drop roll
 *               reads): once the area's file is loaded (+348 set) it points +312 at e.unr's root
 *               {u16, u16 n, own list, rows}, +316 at a.unr's {u32 n, rows}, +320 at o.unr's
 *               {u32 n, rows}; +332 is the file's number in su_ItemAreaDrop.pac (0x08ABD528). The
 *               game uses the loaded files in place, so the server's rows are written over them
 *               (and the game's bytes kept, to put back when the server's rows change). */
#define FN_DROP_OWNER 0x08ABD5ACu

static uint8_t *g_tabs;
static size_t g_tabs_len;
static uint32_t g_tabs_ver = 0xFFFFFFFFu;
static struct { uint32_t owner, entry, e, a, o, ver; int on; } g_ap;
static struct { uint32_t addr; uint8_t len; uint8_t bytes[72]; } g_bk[1024];
static int g_nbk;

static void restore(void) {
    for (int i = g_nbk - 1; i >= 0; i--)
        for (int k = 0; k < g_bk[i].len; k++) psp_write8(g_bk[i].addr + (uint32_t)k, g_bk[i].bytes[k]);
    g_nbk = 0;
}

static uint32_t row_addr(int kind, uint32_t row, uint32_t e, uint32_t a, uint32_t o) {
    /* e.unr's root: u16 own items, u16 enemy rows, the own list, the rows (the roll reads the
     * row count at +2 and the own count at +0: 0x08ABD744, 0x08ABD97C) */
    if (kind == 1) return ram_ok(e) && row < psp_read16(e) ? psp_read32(e + 4u) + 16u * row : 0;
    if (kind == 2) return ram_ok(e) && row < psp_read16(e + 2u) ? psp_read32(e + 8u) + 42u * row : 0;
    if (kind == 3) return ram_ok(a) && row < psp_read32(a) ? psp_read32(a + 4u) + 24u * row : 0;
    if (kind == 4) return ram_ok(o) && row < psp_read32(o) ? psp_read32(o + 4u) + 72u * row : 0;
    return 0;
}

static void hook_drop_owner(void (*original)(void)) {
    const uint32_t owner = psp_cpu.r[PSP_REG_A0];
    original();
    if (!ram_ok(owner) || !psp_read8(owner + 348u)) return;
    const uint32_t ver = oc_tables_version();
    if (ver != g_tabs_ver) {
        uint8_t *t;
        size_t len;
        uint32_t v;
        if (!oc_tables_copy(&t, &len, &v)) return;   /* busy: the next frame */
        free(g_tabs);
        g_tabs = t;
        g_tabs_len = t ? len : 0;
        g_tabs_ver = v;
    }
    const uint32_t entry = psp_read32(owner + 332u), e = psp_read32(owner + 312u), a = psp_read32(owner + 316u), o = psp_read32(owner + 320u);
    const int same = g_ap.on && g_ap.owner == owner && g_ap.entry == entry && g_ap.e == e && g_ap.a == a && g_ap.o == o;
    if (same && g_ap.ver == g_tabs_ver) return;
    if (same) restore();   /* the server's rows changed: the game's first */
    else g_nbk = 0;        /* a new area: its files are new */
    g_ap.on = 1; g_ap.owner = owner; g_ap.entry = entry; g_ap.e = e; g_ap.a = a; g_ap.o = o; g_ap.ver = g_tabs_ver;
    static const uint8_t LEN[5] = { 0, 16, 42, 24, 72 };
    int n = 0, all = 0, mine = 0, bad = 0, bad_kind = 0, bad_row = 0;
    for (size_t p = 0; p + 5 <= g_tabs_len;) {
        const uint32_t table = g_tabs[p] | g_tabs[p + 1] << 8, kind = g_tabs[p + 2], row = g_tabs[p + 3] | g_tabs[p + 4] << 8;
        if (kind < 1 || kind > 4 || p + 5 + LEN[kind] > g_tabs_len) {
            online_log("drop tables: the server's rows end early at byte %u of %u (table %u, kind %u)", (unsigned)p, (unsigned)g_tabs_len, table, kind);
            break;
        }
        const uint8_t *bytes = g_tabs + p + 5;
        p += 5u + LEN[kind];
        all++;
        if (table != entry) continue;
        mine++;
        const uint32_t at = row_addr((int)kind, row, e, a, o);
        if (!ram_ok(at) || !ram_ok(at + LEN[kind]) || g_nbk >= 1024) {
            if (!bad++) { bad_kind = (int)kind; bad_row = (int)row; }
            continue;
        }
        g_bk[g_nbk].addr = at;
        g_bk[g_nbk].len = LEN[kind];
        for (int k = 0; k < LEN[kind]; k++) { g_bk[g_nbk].bytes[k] = psp_read8(at + (uint32_t)k); psp_write8(at + (uint32_t)k, bytes[k]); }
        g_nbk++;
        n++;
    }
    online_log("drop tables: area file %u loaded (e %08X a %08X o %08X): %d of the server's rows written", entry, e, a, o, n);
    if (mine != n || !all != !g_tabs_len)
        online_log("drop tables: %d rows from the server (%u bytes, version %u), %d for this file, %d not placed (first: kind %d row %d; "
                   "own %u, enemy %u, area %u, object %u rows here)", all, (unsigned)g_tabs_len, g_tabs_ver, mine, bad, bad_kind, bad_row,
                   ram_ok(e) ? psp_read16(e) : 0u, ram_ok(e) ? psp_read16(e + 2u) : 0u, ram_ok(a) ? psp_read32(a) : 0u, ram_ok(o) ? psp_read32(o) : 0u);
    else if (all && !mine) online_log("drop tables: %d rows from the server, none for this file", all);
}
