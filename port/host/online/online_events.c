/* Logging around the game's "web event" (a study: what asks for it, what it sends, what comes back).
 *
 * The quest scripts have two functions for it (the interpreter's table at 0x08E94E84 and its
 * neighbours: {function, name, signature}):
 *   0x08955F90  infra.send_webevent_result: when online (0x08A62D64 == 2) with an infra object
 *               (0x08A6B194) and no request pending (its +132): clears the 16-byte answer
 *               (infra +84 -> +13136, 0x08A6B3B4), marks a request pending (+132 = 1) and sets the
 *               quest party's state (0x08961FDC; 0x0894F46C, 0x0894F474). Pushes 11 (asked) or 12.
 *   0x08957558  infra.get_webevent_response ("-iiiiiii"): pushes the answer's words +12, +8, +4
 *               and bytes +3, +2, +1, +0 (7 zeros when offline or without an answer).
 *   0x089574A4  infra.get_account_status ("-iiiii"), its neighbour in the scripts.
 * The request itself: 0x08D1B644 sees the pending mark and 0x08D1B6B4 sends a 72-byte "1E 13"
 * (u32 size, 30, 19, ...; +12 16 bytes of the session, +28 a quest value, +32 a u16, +36 the
 * party's count, then {u32, u8, u8} per member) through 0x08A6A108. 0x0894F250 is the party's
 * check that an answer came (its byte 0 not zero). The request is infra com 30 sub 19, posted to
 * the front server (online_http.c answers it); the answer, com 31 sub 19, is taken by
 * RcvInfraWebEvent (0x08A63B6C): "Result = %d, Flag = [%d, %d, %d] Value = [%d, %d, %d]".
 * In the disc's scripts these functions are imported by 1431 mission scripts (a shared template),
 * first used in its debug functions cw_Dbg_Event_Information and cw_Dbg_Report_Account_Stat.
 *
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"

#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FN_SEND_WEBEVENT   0x08955F90u
#define FN_GET_WEBEVENT    0x08957558u
#define FN_ACCOUNT_STATUS  0x089574A4u
#define FN_PUSH_INT        0x08D341ACu   /* the script interpreter's "push an int result" */
#define FN_EVENT_REQUEST   0x08D1B6B4u
#define FN_INFRA_SEND      0x08A6A108u
#define FN_ANSWER_CAME     0x0894F250u
#define FN_INFRA_OBJECT    0x08A6B194u
#define FN_WEBEVENT_REPLY  0x08A63B6Cu   /* TPsuInfraClient::RcvInfraWebEvent */
#define QUEST_MANAGER      0x08ED2958u   /* the quest manager (0x08B34610's object) */

static int ram(uint32_t a) { return a >= 0x08000000u && a < 0x0A000000u; }

static int g_in;            /* inside a logged script function: its pushes are logged */
static char g_pushed[160];
static int g_npush;

/* where the game is: the quest manager's area kind, area and map number (drop table study) */
static void where(char *out, size_t cap) {
    const uint32_t q = psp_read32(QUEST_MANAGER);
    if (!ram(q)) { snprintf(out, cap, "no quest manager"); return; }
    snprintf(out, cap, "quest kind %d area %d map %d", (int)psp_read32(q + 520u), (int)psp_read32(q + 524u), (int)psp_read32(q + 528u));
}

static uint32_t g_infra;   /* the infra object, as 0x08A6B194 last gave it */

/* the 16-byte answer block, as hex ("-": none) */
static void answer(char *out, size_t cap) {
    const uint32_t p = ram(g_infra) ? psp_read32(g_infra + 84u) : 0;
    if (!ram(p)) { snprintf(out, cap, "-"); return; }
    size_t o = 0;
    for (uint32_t i = 0; i < 16 && o + 3 < cap; i++) o += (size_t)snprintf(out + o, cap - o, "%02X", psp_read8(p + 13136u + i));
}

static void hook_infra_object(void (*original)(void)) {
    original();
    if (ram(psp_cpu.r[PSP_REG_V0])) g_infra = psp_cpu.r[PSP_REG_V0];
}

static void hook_push(void (*original)(void)) {
    if (g_in && g_npush < 12) {
        const size_t l = strlen(g_pushed);
        snprintf(g_pushed + l, sizeof g_pushed - l, "%s%d", g_npush ? " " : "", (int)psp_cpu.r[PSP_REG_A0]);
        g_npush++;
    }
    original();
}

static void logged(const char *name, void (*original)(void)) {
    char w[96], a0[40], a1[40];
    where(w, sizeof w);
    answer(a0, sizeof a0);
    g_in = 1; g_npush = 0; g_pushed[0] = 0;
    original();
    g_in = 0;
    answer(a1, sizeof a1);
    online_log("events: script %s (ra %08X; %s): answer before %s after %s; gave the script: %s", name, psp_cpu.r[PSP_REG_RA], w, a0, a1,
               g_pushed[0] ? g_pushed : "(nothing)");
}
static void hook_send(void (*original)(void)) { logged("infra.send_webevent_result", original); }
static void hook_get(void (*original)(void)) { logged("infra.get_webevent_response", original); }
static void hook_account(void (*original)(void)) { logged("infra.get_account_status", original); }

static void hook_request(void (*original)(void)) {
    char w[96];
    where(w, sizeof w);
    online_log("events: the web event request (1E 13) is being built (%s)", w);
    original();
}

/* the game's infra requests (com 30): the web event's (sub 19) every time, any other sub once */
static void hook_infra_send(void (*original)(void)) {
    const uint32_t m = psp_cpu.r[PSP_REG_A1];
    static uint8_t seen[256];
    if (ram(m) && psp_read8(m + 4u) == 0x1E && (psp_read8(m + 5u) == 19 || !seen[psp_read8(m + 5u)]++)) {
        const uint32_t n = psp_read32(m);
        char hex[3 * 96 + 1];
        size_t o = 0;
        for (uint32_t i = 0; i < n && i < 96; i++) o += (size_t)snprintf(hex + o, sizeof hex - o, "%02X ", psp_read8(m + i));
        online_log("events: the game sends %02X %02X, %u bytes: %s", psp_read8(m + 4u), psp_read8(m + 5u), n, hex);
    }
    original();
}

/* RcvInfraWebEvent (com 31 sub 19's handler): when the reply's status is good it copies +12..+27
 * (Result, Flag[3] as bytes, Value[3] as words) into the answer block */
static void hook_reply(void (*original)(void)) {
    const uint32_t r = psp_cpu.r[PSP_REG_A0];
    if (ram(r))
        online_log("events: the web event answer (1F 13) came: status %d, result %d, flags %d %d %d, values %d %d %d",
                   (int16_t)psp_read16(r + 8u), (int8_t)psp_read8(r + 12u), (int8_t)psp_read8(r + 13u), (int8_t)psp_read8(r + 14u),
                   (int8_t)psp_read8(r + 15u), (int)psp_read32(r + 16u), (int)psp_read32(r + 20u), (int)psp_read32(r + 24u));
    original();
}

static void hook_answer_came(void (*original)(void)) {
    original();
    static uint32_t last = 0xFFFFFFFFu;
    const uint32_t r = psp_cpu.r[PSP_REG_V0];
    if (r != last) {
        char a[40];
        answer(a, sizeof a);
        online_log("events: the party's check for a web event answer: %s (answer %s)", r ? "came" : "none", a);
        last = r;
    }
}

/* The mission's layout roll. When a mission starts, the quest manager (0x0893B3xx, s2) draws a
 * random number in [0, 1) (0x08807D84, 24 bits) and hands it with a weight list {int *weights,
 * int count} to 0x0880B478, a weighted pick that returns an index: the layout. The quest manager
 * keeps it at +568 and copies it into one byte per area at +572; each area then loads
 * "enemy%02d_%04d_r%d.xnr" with it (0x0893B8AC), so r1, r2 ... are the rare layouts with their
 * own enemies. A study: the weights and the pick are logged, and for test runs only the
 * environment variable PSP2I_TEST_LAYOUT (a number, or "rare" for the last) forces the pick. */
#define FN_WEIGHTED_PICK   0x0880B478u
/* Its callers that roll layouts: the quest manager (one layout for all areas), and the party's
 * own roll for a multi-player mission at 0x08D23740 (one per area, kept at +240, or one for all;
 * then one more kept at +236). */
static int layout_roll(uint32_t ra) {
    return ra == 0x0893B73Cu || ra == 0x08D237D8u || ra == 0x08D23814u || ra == 0x08D23858u;
}
static void hook_weighted_pick(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[PSP_REG_RA];
    const uint32_t list = psp_cpu.r[PSP_REG_A0];
    const float roll = psp_cpu.f[12];
    original();
    if (!layout_roll(ra) || !ram(list)) return;
    const uint32_t wp = psp_read32(list);
    const int32_t n = (int32_t)psp_read32(list + 4u);
    char ws[160] = "";
    size_t len = 0;
    for (int32_t i = 0; ram(wp) && i < n && i < 16 && len + 16 < sizeof ws; i++)
        len += (size_t)snprintf(ws + len, sizeof ws - len, "%s%d", i ? " " : "", (int)psp_read32(wp + 4u * (uint32_t)i));
    uint32_t pick = psp_cpu.r[PSP_REG_V0];
    char w[96];
    where(w, sizeof w);
    online_log("events: layout roll %.4f over weights [%s]: layout r%u (from %08X; %s)", (double)roll, ws, pick, ra, w);
    const char *force = getenv("PSP2I_TEST_LAYOUT");
    if (force && *force && n > 0) {
        const long want = strcmp(force, "rare") == 0 ? n - 1 : strtol(force, NULL, 10);
        if (want >= 0 && want < n) {
            psp_cpu.r[PSP_REG_V0] = (uint32_t)want;
            online_log("events: layout forced to r%ld (PSP2I_TEST_LAYOUT=%s, test runs only)", want, force);
        }
    }
}

/* The layout file each area loads: the quest manager formats "enemy%02d_%04d_r%d.xnr" with
 * snprintf (0x08DF2928, a0 = the buffer) at 0x0893B8AC. */
#define FN_SNPRINTF        0x08DF2928u
#define RA_LAYOUT_FILE     0x0893B8B4u
static void hook_snprintf(void (*original)(void)) {
    const uint32_t ra = psp_cpu.r[PSP_REG_RA], buf = psp_cpu.r[PSP_REG_A0];
    original();
    if (ra != RA_LAYOUT_FILE || !ram(buf)) return;
    char name[64];
    int i = 0;
    for (; i < 63; i++) { name[i] = (char)psp_read8(buf + (uint32_t)i); if (!name[i]) break; }
    name[i] = 0;
    char w[96];
    where(w, sizeof w);
    online_log("events: layout file %s (%s)", name, w);
}

/* Enemy types (the event Rappies study): 0x089098C4 loads a type's Param<Name>.xnr (a0 -> its type
 * at +0; the names: 0x08EB9C04 + 4 x type, type 0 = Rappy). Each type logged once per area, with
 * who asked. Where a spawn's type comes from: a layout record's +0 is a slot of EnemyLVTable.unr
 * (su_EnemyLVTablePSP.nbl; 32-byte slots of 4 {type, lowest level, highest level}), looked up by
 * 0x08832F34 for the mission's level. That lookup turns slots 1-4 (RappyAmure, Noel, Paska, Latan)
 * into slot 0 (Rappy) and 6-8 (JaggoAmure, Sonichi, Acte) into 5 (Jaggo), always: the holiday
 * Rappies are switched off in the code. No layout on the disc uses those slots; Summer Rappy (197),
 * Summer Jaggo (198) and Saku Rappy (205) are placed directly and are not changed. */
#define FN_ENEMY_TYPE_LOAD 0x089098C4u
#define ENEMY_NAMES        0x08EB9C04u   /* the game's type 0 is Rappy (the loader reads 0x08EB9C04 + 4 x type) */
static void hook_enemy_type(void (*original)(void)) {
    const uint32_t a0 = psp_cpu.r[PSP_REG_A0];
    static uint8_t seen[256];
    static uint32_t area = 0xFFFFFFFFu;
    const uint32_t q = psp_read32(QUEST_MANAGER);
    const uint32_t now = ram(q) ? psp_read32(q + 528u) * 1000u + psp_read32(q + 524u) : 0;
    if (now != area) { memset(seen, 0, sizeof seen); area = now; }
    const uint32_t t = ram(a0) ? psp_read32(a0) : 0xFFFFFFFFu;
    if (t < 256 && !seen[t]++) {
        const uint32_t np = psp_read32(ENEMY_NAMES + 4u * t);
        char name[40] = "?";
        for (int i = 0; ram(np) && i < 39; i++) { name[i] = (char)psp_read8(np + (uint32_t)i); if (!name[i]) break; name[i + 1] = 0; }
        char w[96];
        where(w, sizeof w);
        online_log("events: enemy type %u (%s) loaded, asked by %08X (%s)", t, name, psp_cpu.r[PSP_REG_RA], w);
    }
    original();
}

void online_events_hooks(void) {
    psp_hook_set(FN_ENEMY_TYPE_LOAD, hook_enemy_type);
    psp_hook_set(FN_WEIGHTED_PICK, hook_weighted_pick);
    psp_hook_set(FN_SNPRINTF, hook_snprintf);
    psp_hook_set(FN_SEND_WEBEVENT, hook_send);
    psp_hook_set(FN_GET_WEBEVENT, hook_get);
    psp_hook_set(FN_ACCOUNT_STATUS, hook_account);
    psp_hook_set(FN_PUSH_INT, hook_push);
    psp_hook_set(FN_EVENT_REQUEST, hook_request);
    psp_hook_set(FN_INFRA_SEND, hook_infra_send);
    psp_hook_set(FN_ANSWER_CAME, hook_answer_came);
    psp_hook_set(FN_INFRA_OBJECT, hook_infra_object);
    psp_hook_set(FN_WEBEVENT_REPLY, hook_reply);
}
