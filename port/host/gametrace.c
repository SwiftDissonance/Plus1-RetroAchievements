/* A dev aid for tracing the game's own logic (rates-drops, 2026-12-17). Not in prod builds.
 *
 * F5 starts a window: every game function that has no hook of its own gets a counting hook, and
 * the game's RAM (0x08800000-0x0A000000) is saved. F5 again ends it: the counts, and for each
 * function its first calls (caller and a0-a3), go to logs\gametrace_N.txt, and the RAM is saved
 * again. Comparing windows (a kill against standing still) points at the game's code; comparing
 * the RAM finds its values. Slow while on. The RAM files are the game's memory: never commit them.
 *
 * PSP2I_GAMETRACE=auto needs no key: from the start, back-to-back windows of AUTO_VB vblanks are
 * recorded until the game closes, and each RAM file holds only the 4 KB pages that changed since the
 * last one (u32 offset + 4096 bytes each; the first holds every page that is not all zero), so a
 * player can just play (controller only) and the windows are matched to what happened afterwards.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#include "gametrace.h"
#include "gamelog.h"
#include "logfile.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GT_SLOTS (1u << 18)
#define GT_CALLS 6
#define GT_LO    0x08804000u
#define GT_HI    0x08F00000u
#define RAM_LO   0x08800000u
#define RAM_LEN  0x01800000u

typedef struct {
    uint32_t addr, count, first_vb;
    uint32_t call[GT_CALLS][6];   /* caller (ra - 8), a0, a1, a2, a3, vblank */
} gt_slot;

static gt_slot *g_slots;
static uint32_t *g_hooked;
static uint32_t g_nhooked;
static volatile int g_want;      /* F5 pressed: toggle at the next vblank (the game thread) */
static int g_on, g_n;
static uint64_t g_vb0;
static char g_dir[700];
static int g_auto, g_installed;
static uint8_t *g_prev;               /* auto: the RAM at the last save */
#define AUTO_VB 120
#define PAGE 4096u

static gt_slot *slot(uint32_t addr) {
    uint32_t i = (addr >> 2) * 2654435761u >> (32 - 18);
    while (g_slots[i].addr && g_slots[i].addr != addr) i = (i + 1) & (GT_SLOTS - 1);
    return &g_slots[i];
}

static void count_hook(void (*original)(void)) {
    const uint32_t addr = psp_hook_addr;
    if (g_on) {
        gt_slot *s = slot(addr);
        s->addr = addr;
        if (s->count < GT_CALLS) {
            uint32_t *c = s->call[s->count];
            c[0] = psp_cpu.r[PSP_REG_RA] - 8;
            c[1] = psp_cpu.r[PSP_REG_A0];
            c[2] = psp_cpu.r[PSP_REG_A1];
            c[3] = psp_cpu.r[PSP_REG_A2];
            c[4] = psp_cpu.r[PSP_REG_A3];
            c[5] = (uint32_t)(psp_sched_vblank_count() - g_vb0);
        }
        if (!s->count) s->first_vb = (uint32_t)(psp_sched_vblank_count() - g_vb0);
        s->count++;
    }
    original();
}

static void save_ram(const char *tag) {
    char name[64], path[800];
    if (g_auto) {
        if (!g_prev) g_prev = (uint8_t *)calloc(1, RAM_LEN);
        const uint8_t *p = (const uint8_t *)psp_mem_ptr(RAM_LO, RAM_LEN);
        if (!g_prev || !p) return;
        snprintf(name, sizeof name, "gametrace_%d.pages", g_n);
        log_path(path, sizeof path, g_dir, name);
        FILE *f = fopen(path, "wb");
        uint32_t changed = 0;
        for (uint32_t off = 0; f && off < RAM_LEN; off += PAGE)
            if (memcmp(p + off, g_prev + off, PAGE)) {
                fwrite(&off, 4, 1, f);
                fwrite(p + off, 1, PAGE, f);
                memcpy(g_prev + off, p + off, PAGE);
                changed++;
            }
        if (f) fclose(f);
        (void)tag;
        return;
    }
    snprintf(name, sizeof name, "gametrace_%d_%s.ram", g_n, tag);
    log_path(path, sizeof path, g_dir, name);
    const void *p = psp_mem_ptr(RAM_LO, RAM_LEN);
    FILE *f = p ? fopen(path, "wb") : NULL;
    if (f) { fwrite(p, 1, RAM_LEN, f); fclose(f); }
    gamelog_note("gametrace: RAM 0x%08X-0x%08X -> %s", RAM_LO, RAM_LO + RAM_LEN, f ? path : "(not saved)");
}

static int by_count(const void *a, const void *b) {
    const gt_slot *x = (const gt_slot *)a, *y = (const gt_slot *)b;
    if (x->count != y->count) return x->count < y->count ? -1 : 1;
    return x->addr < y->addr ? -1 : x->addr > y->addr;
}

static void start(void) {
    if (!g_slots) g_slots = (gt_slot *)calloc(GT_SLOTS, sizeof *g_slots);
    if (!g_hooked) g_hooked = (uint32_t *)malloc(sizeof *g_hooked * (GT_HI - GT_LO) / 4);
    if (!g_slots || !g_hooked) return;
    memset(g_slots, 0, GT_SLOTS * sizeof *g_slots);
    g_n++;
    save_ram("start");
    if (!g_installed) {
        g_nhooked = 0;
        for (uint32_t a = GT_LO; a < GT_HI; a += 4)
            if (psp_hook_hookable(a) && !psp_hook_find(a)) { psp_hook_set(a, count_hook); g_hooked[g_nhooked++] = a; }
        g_installed = 1;
    }
    g_vb0 = psp_sched_vblank_count();
    g_on = 1;
    if (!g_auto)
        gamelog_note("gametrace: window %d started at vblank %llu (%u functions counted); F5 ends it", g_n,
                     (unsigned long long)g_vb0, g_nhooked);
}

static void stop(void) {
    g_on = 0;
    if (!g_auto) {
        for (uint32_t i = 0; i < g_nhooked; i++) psp_hook_set(g_hooked[i], NULL);
        g_installed = 0;
    }
    const uint64_t vbl = psp_sched_vblank_count() - g_vb0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < GT_SLOTS; i++) if (g_slots[i].addr) g_slots[n++] = g_slots[i];
    qsort(g_slots, n, sizeof *g_slots, by_count);
    char name[64], path[800];
    snprintf(name, sizeof name, "gametrace_%d.txt", g_n);
    log_path(path, sizeof path, g_dir, name);
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "# gametrace window %d: %llu vblanks, %u functions called, from vblank %llu\n", g_n,
                (unsigned long long)vbl, n, (unsigned long long)g_vb0);
        fprintf(f, "# function count first_vblank | first calls: caller a0 a1 a2 a3 @vblank\n");
        for (uint32_t i = 0; i < n; i++) {
            const gt_slot *s = &g_slots[i];
            fprintf(f, "%08X %u %u |", s->addr, s->count, s->first_vb);
            for (uint32_t k = 0; k < s->count && k < GT_CALLS; k++)
                fprintf(f, " %08X %08X %08X %08X %08X @%u;", s->call[k][0], s->call[k][1], s->call[k][2],
                        s->call[k][3], s->call[k][4], s->call[k][5]);
            fputc('\n', f);
        }
        fclose(f);
    }
    memset(g_slots, 0, GT_SLOTS * sizeof *g_slots);
    if (g_auto) return;
    save_ram("end");
    gamelog_note("gametrace: window %d ended after %llu vblanks (%u functions) -> %s", g_n,
                 (unsigned long long)vbl, n, path);
}

void gametrace_init(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    const char *e = getenv("PSP2I_GAMETRACE");
    g_auto = e && !strcmp(e, "auto");
}
void gametrace_key(void) { g_want = 1; }

void gametrace_vblank(void) {
    if (g_auto) {
        if (!g_on) { start(); gamelog_note("gametrace: auto, windows of %d vblanks from vblank %llu", AUTO_VB, (unsigned long long)g_vb0); }
        else if (psp_sched_vblank_count() - g_vb0 >= AUTO_VB) { stop(); start(); }
        return;
    }
    if (!g_want) return;
    g_want = 0;
    if (g_on) stop(); else start();
}
