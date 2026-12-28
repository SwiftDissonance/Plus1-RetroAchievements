/* The room for technics, shots and effect pictures (host/effect_limit.c), without the game: the hooks run
 * around stand-ins that do what the game's list and heap functions do.
 *  1. With the limits left to the game: 30, 24 and 6 fit, the next one is refused.
 *  2. With ours: as many as asked fit, in our own memory, and the next one is refused as before.
 *     Given back in any order they all fit again, and a second manager starts with empty lists.
 *  3. The heap is ours, empty and of our size; the game's own copying away and back leaves it alone, and
 *     freeing its memory as the game does finds nothing to free. A heap of the game's is still copied.
 *
 * MIT License (see LICENSE at the repository root). */
#include "effect_limit.h"

#include <stdio.h>
#include <string.h>

#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/mem.h"

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

#define MANAGER   0x09000000u
#define EFFECTS   0x09010000u
#define HEAP      0x09011000u
#define OBJECT    0x09012000u
#define GAME_HEAP 0x09100000u
#define OURS      0x0A000000u

static const uint32_t LIST_AT[3] = { 1140, 1468, 1580 }, OWN_AT[3] = { 780, 1180, 1508 }, OWN_N[3] = { 30, 24, 6 };

static void call(uint32_t fn, void (*game)(void), uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2; psp_cpu.r[PSP_REG_A3] = a3;
    const psp_hook_fn h = psp_hook_find(fn);
    if (h) h(game); else game();
}

/* list: +12 first in use (until +16), +28 first free (until +32), +32 last free; a node: +0 before, +4 next, +8 object */
static void game_nodes_make(void) {
    const uint32_t l = psp_cpu.r[PSP_REG_A0], mem = psp_cpu.r[PSP_REG_A1], bytes = psp_cpu.r[PSP_REG_A2], node = psp_cpu.r[PSP_REG_A3];
    void *p = psp_mem_ptr(mem, bytes);
    CHECK(p != NULL, "no memory at 0x%08X", mem);
    if (!p) return;
    memset(p, 0, bytes);
    psp_write32(l + 4, mem);
    psp_write32(l + 8, 0);  psp_write32(l + 12, l + 16); psp_write32(l + 16, l + 8);  psp_write32(l + 20, 0);
    psp_write32(l + 24, 0); psp_write32(l + 36, 0);
    uint32_t last = l + 24;
    for (uint32_t a = mem; a < mem + bytes; a += node) { psp_write32(last + 4, a); psp_write32(a, last); last = a; }
    psp_write32(last + 4, l + 32);
    psp_write32(l + 32, last);
}
static void game_manager_make(void) {
    const uint32_t m = psp_cpu.r[PSP_REG_A0];
    call(0x08AAF064u, game_nodes_make, m + 728, m + 56, 672, 28);          /* another list: not ours to change */
    CHECK(psp_read32(m + 728 + 4) == m + 56, "the 28-byte list moved");
    for (int i = 0; i < 3; i++) {
        call(0x08AAF064u, game_nodes_make, m + LIST_AT[i], m + OWN_AT[i], OWN_N[i] * 12, 12);
        psp_write32(m + 768 + 4 * (uint32_t)i, m + LIST_AT[i]);
    }
}
static void to_end(uint32_t end, uint32_t node) {   /* a node to the end of a list, out of the one it is in */
    const uint32_t before = psp_read32(end);
    psp_write32(end, node); psp_write32(before + 4, node);
    psp_write32(psp_read32(node) + 4, psp_read32(node + 4));
    psp_write32(psp_read32(node + 4), psp_read32(node));
    psp_write32(node, before); psp_write32(node + 4, end);
}
static void game_attack_add(void) {
    const uint32_t obj = psp_cpu.r[PSP_REG_A0], l = psp_read32(MANAGER + 768 + 4 * psp_cpu.r[PSP_REG_A1]), node = psp_read32(l + 32);
    psp_cpu.r[PSP_REG_V0] = 0;
    if (node == l + 24) return;
    to_end(l + 16, node);
    psp_write32(node + 8, obj);
    psp_cpu.r[PSP_REG_V0] = 1;
}
static int add(uint32_t list) { call(0x08AAE914u, game_attack_add, OBJECT, list, 0, 0); return (int)psp_cpu.r[PSP_REG_V0]; }
static uint32_t fill(uint32_t list) { uint32_t n = 0; while (n < 5000 && add(list)) n++; return n; }
static uint32_t used(uint32_t list) {
    const uint32_t l = MANAGER + LIST_AT[list];
    uint32_t n = 0;
    for (uint32_t a = psp_read32(l + 12); a != l + 16 && n < 5000; a = psp_read32(a + 4)) n++;
    return n;
}
static void take_out(uint32_t list, uint32_t which) {
    const uint32_t l = MANAGER + LIST_AT[list];
    uint32_t a = psp_read32(l + 12);
    while (which--) a = psp_read32(a + 4);
    to_end(l + 32, a);
}

static void game_heap_make(void) {
    const uint32_t h = psp_cpu.r[PSP_REG_A0];
    memset(psp_mem_ptr(GAME_HEAP, 0x70000), 0, 0x70000);
    psp_write32(h + 4, GAME_HEAP); psp_write32(h + 8, 0x70000); psp_write32(h + 12, 16); psp_write32(h + 20, 0x70000 - 8);
    psp_write32(GAME_HEAP, GAME_HEAP + 8); psp_write32(GAME_HEAP + 12, 0x70000 - 8);
}
static int g_moved;
static void game_heap_move(void) { g_moved++; }

static char g_last[400];
static int g_refusals;
#include <stdarg.h>
static void note(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last, sizeof g_last, fmt, ap);
    va_end(ap);
    if (strstr(g_last, "REFUSED")) g_refusals++;
}

int main(void) {
    if (psp_mem_init() != 0) { printf("no memory\n"); return 1; }
    psp_write32(0x08ED8C9Cu, MANAGER);
    psp_write32(0x08ED92FCu, EFFECTS);
    psp_write32(EFFECTS + 8, HEAP);

    const effect_limits game = { 0, 0, 0, 0 }, ours = { 100, 50, 7, 0x100000 };
    effect_limit_set(&game);
    effect_limit_init(1, note);
    call(0x08AAEE78u, game_manager_make, MANAGER, 0, 0, 0);
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t n = fill(i);
        CHECK(n == OWN_N[i], "the game's list %u took %u", i, n);
        CHECK(g_refusals == (int)i + 1, "%d refusals logged", g_refusals);
    }
    call(0x08D5CFECu, game_heap_make, HEAP, 0, 0, 0);
    CHECK(psp_read32(HEAP + 4) == GAME_HEAP && psp_read32(HEAP + 8) == 0x70000, "the game's heap was changed");
    call(0x08AE5FA4u, game_heap_move, 0, 0, 0, 0);
    call(0x08AE5FE0u, game_heap_move, 0, 0, 0, 0);
    CHECK(g_moved == 2, "the game's heap was not copied away and back (%d)", g_moved);

    effect_limit_set(&ours);
    const uint32_t want[3] = { ours.technics, ours.bullets, ours.others };
    uint32_t mem[3] = { 0, 0, 0 };
    for (int round = 0; round < 2; round++) {
        call(0x08AAEE78u, game_manager_make, MANAGER, 0, 0, 0);
        for (uint32_t i = 0; i < 3; i++) {
            const uint32_t at = psp_read32(MANAGER + LIST_AT[i] + 4);
            CHECK(at >= OURS, "list %u is at 0x%08X", i, at);
            CHECK(!round || at == mem[i], "list %u took new memory", i);
            mem[i] = at;
            CHECK(used(i) == 0, "list %u starts with %u", i, used(i));
            const uint32_t n = fill(i);
            CHECK(n == want[i] && used(i) == n, "list %u took %u, has %u", i, n, used(i));
            CHECK(!add(i), "list %u took one too many", i);
            for (uint32_t k = 0; k < n / 2; k++) take_out(i, k);                 /* every second one */
            CHECK(used(i) == n - n / 2, "list %u has %u after giving back", i, used(i));
            CHECK(fill(i) == n / 2 && used(i) == n, "list %u did not fill again", i);
        }
        CHECK(mem[0] + want[0] * 12 <= mem[1] && mem[1] + want[1] * 12 <= mem[2], "the lists overlap");

        call(0x08D5CFECu, game_heap_make, HEAP, 0, 0, 0);
        const uint32_t h = psp_read32(HEAP + 4);
        CHECK(h >= OURS && h >= mem[2] + want[2] * 12 && h + ours.heap <= 0x10000000u, "the heap is at 0x%08X", h);
        CHECK(!(h & 15), "the heap is not aligned");
        CHECK(psp_read32(HEAP + 8) == ours.heap && psp_read32(HEAP + 20) == ours.heap - 8 && psp_read32(HEAP + 12) == 16, "the heap's sizes");
        CHECK(psp_read32(h) == h + 8 && psp_read32(h + 8) == 0 && psp_read32(h + 12) == ours.heap - 8, "the heap's one free block");
        CHECK(psp_read32(h - 16) == 0, "the main heap would take the heap's memory for one of its blocks");
        g_moved = 0;
        psp_write32(h + 64, 0x12345678u);
        call(0x08AE5FA4u, game_heap_move, 0, 0, 0, 0);
        call(0x08AE5FE0u, game_heap_move, 0, 0, 0, 0);
        CHECK(g_moved == 0 && psp_read32(h + 64) == 0x12345678u, "our heap was copied away");
    }
    effect_limit_report();
    CHECK(strstr(g_last, "total:") != NULL, "no totals: %s", g_last);

    printf("test_effect_limit: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
