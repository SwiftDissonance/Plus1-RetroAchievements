/* How many technics, shots and effect pictures can be in play at once. MIT License. Ours.
 *
 * The game has two fixed limits, both found in its code:
 *
 * 1. Three lists of attack objects, made with the technic manager (0x08AAEE78): 30 technics (enemy and
 *    trap attacks use the same list), 24 shots, 6 others, each a 12-byte node of a linked list. A new
 *    object asks for a node (0x08AAE914). With none left it is marked as failed, and its maker
 *    deletes it at once: the caster moves, the technic never happens.
 * 2. One heap of 0x70000 bytes at a fixed place in the PSP's memory for everything the effect
 *    pictures are made of (0x08D5CFEC makes it, 0x08AE5C40 takes from it). With no room left a part of
 *    a picture is left out, and nothing says so.
 *
 * Here both get memory the port has beyond the PSP's (extram.c, below 0x10000000, where the GE reaches
 * it). The game's own code still builds and walks the lists: it is only given more nodes, and nothing
 * counts them or finds one by its number. The heap keeps the game's format and only becomes larger.
 *
 * The game copies the used part of that heap away when it needs the fixed place for something else, and
 * back afterwards (0x08AE5FA4, 0x08AE5FE0). Ours is not in that place, so it stays where it is.
 *
 * Online nothing changes in what is sent: each player's game makes the technic itself from the
 * caster's action, and one whose list is full leaves it out, as it always did. */
#include "effect_limit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "extram.h"
#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/mem.h"

#define FN_MANAGER_MAKE  0x08AAEE78u   /* (manager) */
#define FN_NODES_MAKE    0x08AAF064u   /* (list, memory, bytes, node size, clear) */
#define FN_ATTACK_ADD    0x08AAE914u   /* (object, which list): 1 = it has a node, 0 = none left */
#define FN_FILE_REQUEST  0x08AAD544u   /* (manager, technic file, ...): 0 = no slot */
#define FN_HEAP_MAKE     0x08D5CFECu   /* (heap) */
#define FN_HEAP_TAKE     0x08AE5C40u   /* (bytes): 0 = no room */
#define FN_HEAP_AWAY     0x08AE5FA4u
#define FN_HEAP_BACK     0x08AE5FE0u
#define P_MANAGER        0x08ED8C9Cu
#define P_EFFECTS        0x08ED92FCu   /* -> +8 the heap */
#define MAIN_HEAP        0x08EE2170u   /* +4 -> its free blocks: +4 next, +8 size */

#define NODE        12u
#define LISTS       3u
#define M_LISTS     768u    /* manager: the three lists' addresses */
#define L_FIRST     12u     /* list: first node in use ... */
#define L_END       16u     /* ... until this one */
#define N_NEXT      4u
#define M_FILES     16u     /* manager: the list of loaded technic files */
#define FILES       24u
#define H_BASE      4u      /* heap: its memory, size, free bytes, and the two words the copying away uses */
#define H_SIZE      8u
#define H_FREE      20u
#define H_SAVED     28u
#define H_SAVED_N   32u
#define HEAP_FRONT  32u     /* zeros before it: the game "frees" the heap's memory when it is done, and a block with no owner there is ignored */

static const uint32_t GAME_NODES[LISTS] = { 30, 24, 6 };
static const char *const LIST_NAME[LISTS] = { "technics", "shots", "others" };

/* Four times the game's lists: one full list for each player of a party. Measured (47 technics of one
 * kind at once): 19 KB of pictures and 3.7 KB of draw list each, so 128 need about 2.5 MB and 0.5 MB more
 * list; savelist.c has the room for the lists. */
static effect_limits g_want = { 128, 96, 24, 0x400000 };
static uint32_t g_nodes[LISTS], g_have[LISTS];   /* our memory for each list, and how many nodes it has now */
static uint32_t g_heap;
static int g_making;

static void (*g_note)(const char *fmt, ...);
static uint32_t g_peak[LISTS], g_refused[LISTS], g_added[LISTS];
static uint32_t g_heap_peak, g_heap_step, g_heap_refused, g_files_peak, g_files_refused;
static unsigned g_lines;
#define MAX_LINES 300u

void effect_limit_set(const effect_limits *l) { g_want = *l; }

static uint32_t wanted(uint32_t list) { return list == 0 ? g_want.technics : list == 1 ? g_want.bullets : g_want.others; }

static void hook_manager_make(void (*original)(void)) {
    g_making = 1;
    original();
    g_making = 0;
}

static void hook_nodes_make(void (*original)(void)) {
    if (g_making && psp_cpu.r[PSP_REG_A3] == NODE) {
        for (uint32_t i = 0; i < LISTS; i++) {
            if (psp_cpu.r[PSP_REG_A2] != GAME_NODES[i] * NODE) continue;
            const uint32_t n = wanted(i);
            g_have[i] = GAME_NODES[i];
            if (n && !g_nodes[i]) g_nodes[i] = extram_alloc(n * NODE);
            if (n && g_nodes[i]) {
                psp_cpu.r[PSP_REG_A1] = g_nodes[i];
                psp_cpu.r[PSP_REG_A2] = n * NODE;
                g_have[i] = n;
            }
            break;
        }
    }
    original();
}

static void hook_heap_make(void (*original)(void)) {
    const uint32_t heap = psp_cpu.r[PSP_REG_A0];
    original();
    if (!heap || !g_want.heap) return;
    if (!g_heap) {
        const uint32_t a = extram_alloc(g_want.heap + HEAP_FRONT);
        if (!a) return;
        g_heap = a + HEAP_FRONT;
    }
    uint8_t *p = (uint8_t *)psp_mem_ptr(g_heap - HEAP_FRONT, g_want.heap + HEAP_FRONT);
    if (!p) return;
    memset(p, 0, g_want.heap + HEAP_FRONT);
    psp_write32(heap + H_BASE, g_heap);
    psp_write32(heap + H_SIZE, g_want.heap);
    psp_write32(heap + H_FREE, g_want.heap - 8);
    psp_write32(heap + H_SAVED, 0);
    psp_write32(heap + H_SAVED_N, 0);
    psp_write32(g_heap, g_heap + 8);              /* -> the first free block: next, size */
    psp_write32(g_heap + 12, g_want.heap - 8);
}

static uint32_t effect_heap(void) {
    const uint32_t e = psp_read32(P_EFFECTS);
    return e ? psp_read32(e + 8) : 0;
}

static void hook_heap_move(void (*original)(void)) {
    const uint32_t heap = effect_heap();
    if (heap && g_heap && psp_read32(heap + H_BASE) == g_heap) return;
    original();
}

/* ---- the log ---- */

static int line_left(void) {
    if (!g_note || g_lines >= MAX_LINES) return 0;
    if (++g_lines == MAX_LINES) { g_note("[effects] no more lines; the totals come at the end"); return 0; }
    return 1;
}

static uint32_t in_use(uint32_t list) {
    uint32_t n = 0;
    for (uint32_t a = psp_read32(list + L_FIRST); a && a != list + L_END && n < 100000; a = psp_read32(a + N_NEXT)) n++;
    return n;
}

static void main_heap(uint32_t *total, uint32_t *largest) {
    const uint32_t head = psp_read32(MAIN_HEAP + 4);
    unsigned n = 0;
    *total = *largest = 0;
    for (uint32_t a = head ? psp_read32(head + 4) : 0; a && n < 100000; a = psp_read32(a + 4), n++) {
        const uint32_t size = psp_read32(a + 8);
        *total += size;
        if (size > *largest) *largest = size;
    }
}

static void hook_attack_add(void (*original)(void)) {
    const uint32_t obj = psp_cpu.r[PSP_REG_A0], i = psp_cpu.r[PSP_REG_A1];
    original();
    const uint32_t manager = psp_read32(P_MANAGER);
    if (!manager || !obj || i >= LISTS) return;
    const uint32_t n = in_use(psp_read32(manager + M_LISTS + 4 * i));
    if (!psp_cpu.r[PSP_REG_V0]) {
        g_refused[i]++;
        if (line_left()) g_note("[effects] REFUSED: %s, %u of %u in play (technic %u, owner %d); refused so far %u", LIST_NAME[i], n,
                                g_have[i], i ? 0u : psp_read8(obj + 135), i ? 0 : (int)psp_read32(obj + 80), g_refused[i]);
        return;
    }
    g_added[i]++;
    if (n <= g_peak[i]) return;
    g_peak[i] = n;
    uint32_t total, largest;
    main_heap(&total, &largest);
    if (line_left()) g_note("[effects] most %s so far: %u of %u (the game's own limit: %u); main memory free %u KB, largest piece %u KB",
                            LIST_NAME[i], n, g_have[i], GAME_NODES[i], total / 1024u, largest / 1024u);
}

static void hook_heap_take(void (*original)(void)) {
    const uint32_t bytes = psp_cpu.r[PSP_REG_A0];
    original();
    const uint32_t heap = effect_heap();
    if (!heap) return;
    const uint32_t size = psp_read32(heap + H_SIZE), used = size - 8 - psp_read32(heap + H_FREE);
    if (!psp_cpu.r[PSP_REG_V0] && bytes) {
        g_heap_refused++;
        if (line_left()) g_note("[effects] REFUSED: %u bytes for a picture, %u of %u KB in use; refused so far %u", bytes, used / 1024u, size / 1024u, g_heap_refused);
    }
    if (used > g_heap_peak) g_heap_peak = used;
    if (used / 32768u > g_heap_step) {
        g_heap_step = used / 32768u;
        if (line_left()) g_note("[effects] most picture memory so far: %u of %u KB (the game's own limit: 448)", used / 1024u, size / 1024u);
    }
}

static void hook_file_request(void (*original)(void)) {
    const uint32_t manager = psp_cpu.r[PSP_REG_A0];
    const int32_t file = (int16_t)psp_cpu.r[PSP_REG_A1];
    original();
    if (file < 0 || file >= 192) return;
    const uint32_t ok = psp_cpu.r[PSP_REG_V0], n = in_use(manager + M_FILES);
    if (!ok) {
        g_files_refused++;
        if (line_left()) g_note("[effects] REFUSED: technic file %d not taken, %u of %u slots in use; refused so far %u", file, n, FILES, g_files_refused);
    }
    if (n > g_files_peak) {
        g_files_peak = n;
        if (line_left()) g_note("[effects] most technic files so far: %u of %u", n, FILES);
    }
}

void effect_limit_report(void) {
    if (!g_note) return;
    for (uint32_t i = 0; i < LISTS; i++)
        g_note("[effects] total: %s: %u made, most at once %u of %u (the game's own limit: %u), refused %u",
               LIST_NAME[i], g_added[i], g_peak[i], g_have[i], GAME_NODES[i], g_refused[i]);
    g_note("[effects] total: picture memory: most %u KB (the game's own limit: 448), refused %u; technic files: most %u of %u, refused %u",
           (g_heap_peak + 1023u) / 1024u, g_heap_refused, g_files_peak, FILES, g_files_refused);
}

#ifndef PSP2I_PROD
/* Test runs. PSP2I_TEST_TECHNICS, _BULLETS, _EFFECT_KB = <n>: other limits (0 = the game's own).
 * PSP2I_TEST_CAST_REPEAT=<n>: every cast and every shot is made n times, so one player fills a list. */
#define FN_CAST 0x08AAF170u
#define FN_SHOOT 0x08AC9DBCu
static int g_repeat;
static void hook_repeat(void (*original)(void)) {
    const uint32_t a0 = psp_cpu.r[PSP_REG_A0], a1 = psp_cpu.r[PSP_REG_A1], a2 = psp_cpu.r[PSP_REG_A2], a3 = psp_cpu.r[PSP_REG_A3], ra = psp_cpu.r[PSP_REG_RA];
    original();
    const uint32_t v0 = psp_cpu.r[PSP_REG_V0];
    for (int k = 1; v0 && k < g_repeat; k++) {
        psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2; psp_cpu.r[PSP_REG_A3] = a3; psp_cpu.r[PSP_REG_RA] = ra;
        original();
    }
    psp_cpu.r[PSP_REG_V0] = v0;
}
static void env_number(const char *name, uint32_t *to, uint32_t unit) {
    const char *e = getenv(name);
    if (e && *e) *to = (uint32_t)strtoul(e, NULL, 0) * unit;
}
#endif

void effect_limit_init(int log, void (*note)(const char *fmt, ...)) {
#ifndef PSP2I_PROD
    env_number("PSP2I_TEST_TECHNICS", &g_want.technics, 1);
    env_number("PSP2I_TEST_BULLETS", &g_want.bullets, 1);
    env_number("PSP2I_TEST_EFFECT_KB", &g_want.heap, 1024);
    const char *r = getenv("PSP2I_TEST_CAST_REPEAT");
    g_repeat = r ? atoi(r) : 0;
    if (g_repeat > 1) { psp_hook_set(FN_CAST, hook_repeat); psp_hook_set(FN_SHOOT, hook_repeat); }
#endif
    psp_hook_set(FN_MANAGER_MAKE, hook_manager_make);
    psp_hook_set(FN_NODES_MAKE, hook_nodes_make);
    psp_hook_set(FN_HEAP_MAKE, hook_heap_make);
    psp_hook_set(FN_HEAP_AWAY, hook_heap_move);
    psp_hook_set(FN_HEAP_BACK, hook_heap_move);
    if (!log) return;
    g_note = note;
    psp_hook_set(FN_ATTACK_ADD, hook_attack_add);
    psp_hook_set(FN_HEAP_TAKE, hook_heap_take);
    psp_hook_set(FN_FILE_REQUEST, hook_file_request);
    note("[effects] log on: room for %u technics, %u shots, %u others, %u KB of pictures (0 = the game's own 30, 24, 6, 448)",
         g_want.technics, g_want.bullets, g_want.others, g_want.heap / 1024u);
}
