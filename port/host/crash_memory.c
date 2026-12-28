/* The game's memory in a crash report (see crash_memory.h).
 * MIT License (see LICENSE at the repository root). */
#include "crash_memory.h"

#include <psprecomp/cpu.h>
#include <psprecomp/mem.h>
#include <psprecomp/secrets.h>

#include <stdint.h>
#include <string.h>

#define GAME_RAM_SIZE 0x02000000u   /* the PSP's memory; above it is the port's own (textures) */

static const struct { uint32_t addr, size; } RANGES[] = {
    { PSP_RAM_BASE,     GAME_RAM_SIZE },
    { PSP_VRAM_BASE,    PSP_VRAM_SIZE },
    { PSP_SCRATCH_BASE, PSP_SCRATCH_SIZE },
};
#define NRANGES 3

static uint8_t g_buf[65536];

static const uint8_t *range_ptr(int i) {
    return i == 0 ? psp_mem.ram : i == 1 ? psp_mem.vram : psp_mem.scratch;
}

static void old_name(const char *path, char *out, size_t cap) {
    const char *dot = strrchr(path, '.');
    if (!dot || strchr(dot, '/') || strchr(dot, '\\')) dot = path + strlen(path);
    snprintf(out, cap, "%.*s.old%s", (int)(dot - path), path, dot);
}

static void keep_old(const char *path) {
    char old[800];
    old_name(path, old, sizeof old);
    remove(old);
    rename(path, old);
}

void crash_memory_rotate(const char *path, long limit) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fclose(f);
    if (n > limit) keep_old(path);
}

static void put32(uint32_t *at, uint32_t v) {
    for (int i = 0; i < 4; i++) g_buf[(*at)++] = (uint8_t)(v >> (8 * i));
}
static void putf(uint32_t *at, float f) { uint32_t v; memcpy(&v, &f, 4); put32(at, v); }

static int write_header(FILE *f) {
    memset(g_buf, 0, CRASH_MEMORY_DATA);
    memcpy(g_buf, CRASH_MEMORY_MAGIC, 8);
    uint32_t at = 8, off = (uint32_t)CRASH_MEMORY_DATA;
    put32(&at, 1);
    put32(&at, NRANGES);
    for (int i = 0; i < NRANGES; i++) {
        put32(&at, RANGES[i].addr); put32(&at, RANGES[i].size); put32(&at, off);
        off += RANGES[i].size;
    }
    at = 256;   /* the registers: r0-r31, hi, lo, pc, f0-f31, fcr31, the 128 of the VFPU, its cc */
    for (int i = 0; i < 32; i++) put32(&at, psp_cpu.r[i]);
    put32(&at, psp_cpu.hi); put32(&at, psp_cpu.lo); put32(&at, psp_cpu.pc);
    for (int i = 0; i < 32; i++) putf(&at, psp_cpu.f[i]);
    put32(&at, psp_cpu.fcr31);
    for (int i = 0; i < 128; i++) putf(&at, psp_cpu.v[i]);
    put32(&at, psp_cpu.vfpu_cc);
    psp_secret_copy(g_buf, g_buf, CRASH_MEMORY_DATA, 0, 0);
    return fwrite(g_buf, 1, CRASH_MEMORY_DATA, f) == CRASH_MEMORY_DATA;
}

int crash_memory_save(const char *path, const char **why) {
    *why = "";
    if (!psp_mem.ram || !psp_mem.vram || !psp_mem.scratch) { *why = "the game was not started yet"; return -1; }
    if (!psp_secret_game_known()) { *why = "the game had not opened a save yet, so its save key could not be left out"; return -1; }
    keep_old(path);
    FILE *f = fopen(path, "wb");
    if (!f) { *why = "the file could not be made"; return -1; }
    int ok = write_header(f);
    for (int i = 0; ok && i < NRANGES; i++) {
        const uint8_t *m = range_ptr(i);
        for (uint32_t at = 0; ok && at < RANGES[i].size; ) {
            const uint32_t left = RANGES[i].size - at, n = left < sizeof g_buf ? left : (uint32_t)sizeof g_buf;
            psp_secret_copy(g_buf, m + at, n, at, left - n);
            ok = fwrite(g_buf, 1, n, f) == n;
            at += n;
        }
    }
    if (fclose(f) != 0) ok = 0;
    if (!ok) { remove(path); *why = "it could not be written (is the disk full?)"; return -1; }
    return 0;
}

/* `n` bytes at `addr`, cut to the range they are in, 16 to a line; `mark`: the register's value. */
static void dump(FILE *f, uint32_t addr, uint32_t n, uint32_t mark) {
    for (int i = 0; i < NRANGES; i++) {
        const uint32_t base = RANGES[i].addr, end = base + RANGES[i].size;
        if (mark < base || mark >= end) continue;
        uint32_t a = addr < base ? base : addr, stop = addr + n > end ? end : addr + n;
        uint8_t b[640];
        if (stop - a > sizeof b) stop = a + (uint32_t)sizeof b;
        psp_secret_copy(b, range_ptr(i) + (a - base), stop - a, a - base, end - stop);
        for (uint32_t o = 0; o + 16 <= stop - a; o += 16) {
            fprintf(f, "    %08X%c", a + o, mark >= a + o && mark < a + o + 16 ? '>' : ' ');
            for (int w = 0; w < 4; w++) {
                uint32_t v = 0;
                for (int k = 3; k >= 0; k--) v = v << 8 | b[o + (uint32_t)(w * 4 + k)];
                fprintf(f, " %08X", v);
            }
            fprintf(f, "\n");
        }
    }
}

static int in_game(uint32_t a) {
    for (int i = 0; i < NRANGES; i++) if (a >= RANGES[i].addr && a < RANGES[i].addr + RANGES[i].size) return 1;
    return 0;
}

void crash_memory_regs(uint32_t r[32]) {
    psp_secret_copy((uint8_t *)r, (const uint8_t *)psp_cpu.r, 32 * 4, 0, 0);
}

void crash_memory_text(FILE *f) {
    uint32_t r[32];
    if (!psp_mem.ram || !psp_mem.vram || !psp_mem.scratch || !psp_secret_game_known()) return;
    crash_memory_regs(r);
    fprintf(f, "  the game's memory around its registers (32-bit words; > is the line a register points at):\n");
    for (int i = 1; i < 32; i++) {
        const uint32_t v = r[i] & PSP_ADDR_MASK, a = v & ~15u;
        int seen = 0;
        for (int k = 1; k < i; k++) if ((r[k] & PSP_ADDR_MASK & ~15u) == a) seen = 1;
        if (seen || !in_game(v)) continue;
        const int sp = i == PSP_REG_SP;
        fprintf(f, "   %s 0x%08X\n", psp_reg_names[i], r[i]);
        dump(f, sp ? a : a - 32, sp ? 640 : 128, v);
    }
}

int crash_memory_clean_file(const char *path) {
    FILE *f = fopen(path, "r+b");
    if (!f) return -1;
    int hits = 0, ok = 1;
    long at = 0;
    for (;;) {   /* each step starts 15 bytes early, for a key across two of them */
        if (fseek(f, at, SEEK_SET) != 0) { ok = 0; break; }
        const size_t n = fread(g_buf, 1, sizeof g_buf, f);
        const unsigned h = psp_secret_copy(g_buf, g_buf, n, 0, 0);
        if (h) {
            hits += (int)h;
            if (fseek(f, at, SEEK_SET) != 0 || fwrite(g_buf, 1, n, f) != n) { ok = 0; break; }
        }
        if (n < sizeof g_buf) { if (ferror(f)) ok = 0; break; }
        at += (long)n - 15;
    }
    if (fclose(f) != 0) ok = 0;
    return ok ? hits : -1;
}
