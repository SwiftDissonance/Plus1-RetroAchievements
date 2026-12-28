/* The game-side online layer's glue: registration, the vblank pump, guest callbacks.
 * MIT License (see LICENSE at the repository root). */
#include "online.h"
#include "online_hle.h"
#include "oc_client.h"
#include "proto.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void (*g_log)(const char *fmt, ...);

void online_log(const char *fmt, ...) {
    char line[800];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "online: %s\n", line);
    if (g_log) g_log("[online] %s", line);
}

void online_setup(const char *profile_dir, const char *game_dir, int owner, void (*log)(const char *fmt, ...)) {
    g_log = log;
    oc_setup(profile_dir, game_dir, owner, log);
}

void online_set_notice(void (*fn)(const char *text, unsigned ms, uint32_t rgb)) { oc_set_notice(fn); }
void online_set_plugins(int (*fn)(struct oc_plugin *out, int max)) { oc_set_plugins(fn); }

void online_server(char *out, int cap) { oc_server(out, (size_t)cap); }
void online_set_server(const char *v) { oc_set_server(v); }
const char *online_saved_server(int i) { return oc_saved_server(i); }
const char *online_saved_name(int i) { return oc_saved_name(i); }
void online_forget_server(const char *addr) { oc_forget_server(addr); }
void online_name_server(const char *addr, const char *name) { oc_name_server(addr, name); }
const char *online_saved_account(int i) { return oc_saved_account(i); }
const char *online_saved_password(int i) { return oc_saved_password(i); }
void online_set_account(const char *addr, const char *account, const char *password) { oc_set_account(addr, account, password); }
int online_command(const char *line) { return oc_command(line); }
int online_connected(void) { return oc_state(NULL, 0, NULL) == OC_READY; }

void online_register(void) {
    online_http_register();
    online_np_register();
    online_inet_register();
    online_matching_register();
    online_screens_hooks();
    online_rates_hooks();
    online_move_hooks();
    online_drops_hooks();
    online_events_hooks();
}

uint32_t online_call(uint32_t func, const uint32_t *args, int n) {
    if (!func || !psp_lookup(func)) { online_log("callback 0x%08X is not a game function: not called", func); return 0; }
    uint32_t a[8] = { 0 };
    for (int i = 0; i < n && i < 8; i++) a[i] = args[i];
    /* psp_sched_call_interrupt5 sets a0-a3 and t0; t1-t3 are set here and put back after. */
    const psp_cpu_state saved = psp_cpu;
    psp_cpu.r[PSP_REG_T1] = a[5];
    psp_cpu.r[PSP_REG_T2] = a[6];
    psp_cpu.r[PSP_REG_T3] = a[7];
    const uint32_t r = psp_sched_call_interrupt5(func, a);
    psp_cpu = saved;
    return r;
}

int online_wait_us(uint32_t us) { return psp_thread_delay(us); }

#define LATER_MAX 256
static struct { void (*fn)(void *); void *ctx; } g_later[LATER_MAX];
static int g_nlater;

void online_later(void (*fn)(void *ctx), void *ctx) {
    if (g_nlater >= LATER_MAX) { online_log("too many callbacks waiting: one dropped"); return; }
    g_later[g_nlater].fn = fn;
    g_later[g_nlater].ctx = ctx;
    g_nlater++;
}

void online_vblank(void) {
    if (!psp_intr_enabled()) return;
    online_inet_vblank();
    online_np_vblank();
    online_matching_vblank();
    online_move_vblank();
    /* Callbacks queued by requests, in order (one may queue more: those wait a frame). */
    const int n = g_nlater;
    for (int i = 0; i < n; i++) g_later[i].fn(g_later[i].ctx);
    memmove(&g_later[0], &g_later[n], sizeof g_later[0] * (size_t)(g_nlater - n));
    g_nlater -= n;
}

/* ---- The lobby's two big screens ------------------------------------------------
 * The server's picture is one 256 x 256 GIM: the right screen's frame in rows 0-127, the left's in
 * rows 128-255. The game draws both screens from the one picture (the right screen first, 4 x 4
 * tiles each), so during the screens' draw each tile's v is moved into its screen's half. A
 * 256 x 128 picture (our transparent one) is drawn as the game draws it. */
#define FN_SCREENS_DRAW 0x089AA6FCu   /* the lobby screens object's draw */
#define FN_TILE         0x08D7A74Cu   /* a0 = 1, a1 = 4 corners of 24 bytes (v at +20), a2 = 4 */

static volatile int g_split;          /* the picture the game holds has both screens' halves */
static int g_in_draw, g_tiles;

static void hook_screens_draw(void (*original)(void)) {
    if (!g_split) { original(); return; }
    g_in_draw = 1;
    g_tiles = 0;
    original();
    g_in_draw = 0;
}

static void hook_tile(void (*original)(void)) {
    if (!g_in_draw || psp_cpu.r[4] != 1 || psp_cpu.r[6] != 4 || g_tiles >= 32) { original(); return; }
    const uint32_t corners = psp_cpu.r[5];
    const float half = g_tiles++ < 16 ? 0.0f : 0.5f;   /* the right screen first: the top half */
    uint32_t saved[4];
    for (int i = 0; i < 4; i++) {
        const uint32_t at = corners + 24u * (uint32_t)i + 20u;
        saved[i] = psp_read32(at);
        float v;
        memcpy(&v, &saved[i], 4);
        v = v * 0.5f + half;
        uint32_t w;
        memcpy(&w, &v, 4);
        psp_write32(at, w);
    }
    original();
    for (int i = 0; i < 4; i++) psp_write32(corners + 24u * (uint32_t)i + 20u, saved[i]);
}

void online_screens_hooks(void) {
    psp_hook_set(FN_SCREENS_DRAW, hook_screens_draw);
    psp_hook_set(FN_TILE, hook_tile);
}

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }

uint8_t *online_screens_picture(uint32_t lobby, uint32_t *len) {
    uint32_t n = 0;
    uint8_t *g = oc_text(PO_CONTENT_FRAME, &n);
    /* Ours: 8-bit indexed, 256 wide, 128 or 256 high, its pixels where the game expects them. */
    if (g && n >= 0x80 && !memcmp(g, "MIG.00.1PSP", 12) && rd16(g + 0x44) == 5 && rd16(g + 0x48) == 256 &&
        (rd16(g + 0x4A) == 128 || rd16(g + 0x4A) == 256) && n >= 0x80u + 256u * rd16(g + 0x4A)) {
        g_split = rd16(g + 0x4A) == 256;
        online_log("lobby %u screens: the server's picture (%u bytes, %s)", lobby, n, g_split ? "one per screen" : "both screens");
        *len = n;
        return g;
    }
    if (g && n) online_log("lobby %u screens: the server's picture (%u bytes) is not one the game reads: none shown", lobby, n);
    free(g);
    g_split = 0;
    return online_gim_blank(len);
}
