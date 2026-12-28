/* The snapshot key (STATUS 6aa; d3d11.c "The snapshot key"): the Direct3D 11 renderer on a
 * hardware device, fed by the real GE (psprecomp) with a textured sprite.
 *  1. A normal frame: every texture matches memory, no pictures.
 *  2. Texture memory overwritten between two draws of one frame: the second draw is drawn
 *     from the stale upload (the cache checks once per frame); the snapshot must say so.
 *  3. The GPU copy spoiled with memory unchanged: only the pixel check can see it.
 *  4. TEXTURE SCALING: the 4x copy must match xBR of a fresh decode (no false alarm).
 *  5. One mip level spoiled on the GPU: only the per-level box check can see it.
 *  6. A PNG budget too small for every level: the smallest levels are dropped first.
 * Each draw also records what it really bound (view, sampler) and every mip level.
 * Each snapshot goes to its own folder under the working folder's test_d3d_snapshot\.
 *
 * MIT License (see LICENSE at the repository root). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "psprecomp/hle.h"
#include "psprecomp/render.h"
#include "psprecomp/mem.h"
#include "psprecomp/cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snapshot.h"
#include "texscale.h"

int  d3d11_init(void);
int  d3d11_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h);
int  d3d11_test_spoil_gpu(void);
int  d3d11_test_spoil_mip(int level);
void d3d11_test_snap_budget(unsigned long long bytes);

/* d3d11.c asks present.c for the window's device; the test has no window: it makes its own. */
int present_device(void **dev, void **ctx) { (void)dev; (void)ctx; return -1; }
/* texture_pack.c writes to the game log (gamelog.c); here nothing. */
void gamelog_note(const char *fmt, ...) { (void)fmt; }

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

#define FB     0x04000000u
#define LIST   0x08800000u
#define VERTS  0x08810000u
#define TEX    0x08900000u
#define TW     64u

static uint32_t call(uint32_t nid, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2; psp_cpu.r[PSP_REG_A3] = a3;
    psp_hle_call(nid);
    return psp_cpu.r[PSP_REG_V0];
}

static uint32_t g_pc;
static void cmd(uint8_t op, uint32_t arg) { psp_write32(LIST + g_pc, ((uint32_t)op << 24) | (arg & 0xFFFFFF)); g_pc += 4; }

/* One list: a 64x64 RGBA8888 texture at TEX on a through-mode sprite. */
static void draw_sprite(void) {
    g_pc = 0;
    cmd(0x10, (VERTS >> 8) & 0xFF0000);
    cmd(0x9C, FB & 0xFFFFFF);
    cmd(0x9D, ((FB >> 8) & 0xFF0000) | 512);
    cmd(0xD2, 3);                                          /* frame buffer 8888 */
    cmd(0xD4, 0);
    cmd(0xD5, (271u << 10) | 479u);
    cmd(0x12, 2u | (7u << 2) | (2u << 7) | (1u << 23));   /* 16-bit UV, 8888 colour, 16-bit position, through */
    cmd(0x01, VERTS & 0xFFFFFF);
    cmd(0x1E, 1);                                          /* texturing on */
    cmd(0xA0, TEX & 0xFFFFF0u);
    cmd(0xA8, ((TEX >> 8) & 0x0F0000u) | TW);
    cmd(0xB8, 6u | (6u << 8));                             /* 64 x 64 */
    cmd(0xC3, 3);                                          /* 8888 */
    cmd(0xC9, 3);                                          /* replace */
    static const int16_t XY[2][2] = { { 10, 10 }, { 10 + TW, 10 + TW } };
    for (int i = 0; i < 2; i++) {
        const uint32_t a = VERTS + (uint32_t)i * 16;
        psp_write16(a, (uint16_t)(i * TW)); psp_write16(a + 2, (uint16_t)(i * TW));
        psp_write32(a + 4, 0xFFFFFFFFu);
        psp_write16(a + 8, (uint16_t)XY[i][0]); psp_write16(a + 10, (uint16_t)XY[i][1]);
        psp_write16(a + 12, 0);
    }
    cmd(0x04, (6u << 16) | 2);
    cmd(0x0F, 0);
    cmd(0x0C, 0);
    call(0xAB49E76A, LIST, 0, 0, 0);                       /* sceGeListEnQueue: runs it */
}

static void fill_texture(uint32_t seed) {
    for (uint32_t y = 0; y < TW; y++)
        for (uint32_t x = 0; x < TW; x++)          /* edges for xBR to work on: blocks and a diagonal */
            psp_write32(TEX + (y * TW + x) * 4, ((x / 8 + y / 8 + seed) & 1) || x == y ? 0xFF2050E0u ^ seed : 0x80F0C010u);
}

static uint32_t g_out[480 * 272];
static void flip(void) {
    call(0x289D82FE, FB, 512, 3, 1);                       /* sceDisplaySetFrameBuf: the game's flip */
    d3d11_present(FB, 512, 3, g_out, 480, 272);            /* the vblank that shows it */
}

static int g_done, g_textures, g_differ;
static char g_dir[700];
static void done(const char *dir, const char *summary, int textures, int differ) {
    g_done++; g_textures = textures; g_differ = differ;
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    printf("  snapshot %s: %s\n", dir, summary);
}

static char g_base[600];
static int start(const char *name) {
    char dir[700];
    snprintf(dir, sizeof dir, "%s\\%s", g_base, name);
    g_done = 0;
    return d3d11_snapshot_request(dir, done);
}

static int exists(const char *name) {
    char p[800];
    snprintf(p, sizeof p, "%s\\%s", g_dir, name);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

static int file_has(const char *name, const char *what) {
    char p[800];
    snprintf(p, sizeof p, "%s\\%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    static char buf[1 << 20];
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, what) != NULL;
}

/* PNG files the snapshot wrote must be whole: the signature, and the IEND chunk at the end. */
static int png_ok(const char *name) {
    char p[800];
    snprintf(p, sizeof p, "%s\\%s", g_dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    uint8_t s[8], e[8];
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    const int ok1 = fread(s, 1, 8, f) == 8;
    fseek(f, n - 8, SEEK_SET);
    const int ok2 = fread(e, 1, 8, f) == 8;
    fclose(f);
    return ok1 && ok2 && s[0] == 0x89 && s[1] == 'P' && !memcmp(e, "IEND", 4);
}

int main(void) {
    if (psp_mem_init() != 0) { printf("memory init failed\n"); return 1; }
    psp_cpu_reset();
    psp_hle_init();
    psp_cpu.r[PSP_REG_SP] = 0x08F00000u;
    if (d3d11_init() != 0) { printf("test_d3d_snapshot: no Direct3D 11 device here: nothing tested\n"); return 1; }
    GetCurrentDirectoryA(sizeof g_base - 32, g_base);
    strcat(g_base, "\\test_d3d_snapshot");
    CreateDirectoryA(g_base, NULL);

    fill_texture(0);
    draw_sprite(); flip();                                 /* uploaded once, before any snapshot */

    /* 1. a normal frame */
    CHECK(start("1_normal") == 0, "the request is taken");
    CHECK(start("busy") == -1, "a second request while one is taken is refused");
    flip();                                                /* the next frame starts: recording */
    draw_sprite(); draw_sprite();
    flip();                                                /* that frame is shown: written */
    CHECK(g_done == 1, "the snapshot finished (%d)", g_done);
    CHECK(g_textures == 1 && g_differ == 0, "a normal frame: 1 texture, none differ (%d, %d)", g_textures, g_differ);
    CHECK(exists("screenshot.png") && png_ok("screenshot.png"), "the screenshot is a whole PNG");
    CHECK(exists("textures.txt") && exists("report.txt") && exists("draws.txt"), "the three text files");
    CHECK(file_has("textures.txt", "2 draws") && file_has("textures.txt", "GPU 1x same as a fresh decode"), "one row, two draws, pixels the same");
    CHECK(!exists("0001_memory_1x.png"), "no pictures when nothing differs");
    CHECK(file_has("report.txt", "Texture cache: 1 of 512"), "the report counts the cache");
    CHECK(file_has("textures.txt", "bound at draw 1: the cache entry's srv (its 1x decode)") && file_has("textures.txt", "the same object texture_view gave"),
          "the bound view is named and is the one texture_view gave");
    CHECK(file_has("textures.txt", "sampler") && file_has("textures.txt", "filter point (min, mag, mip)") && file_has("textures.txt", "address U wrap V wrap")
          && file_has("textures.txt", "LOD 0.00 to max"), "the sampler: filter, address, LOD");
    CHECK(file_has("textures.txt", "64x64, 7 levels") && file_has("textures.txt", "the view: 7 levels from 0"), "the bound texture's levels and the view's");
    CHECK(file_has("draws.txt", "draw 1 bound: the cache entry's srv") && file_has("draws.txt", "draw 2 bound: the cache entry's srv"), "draws.txt: what each draw bound");
    CHECK(!file_has("textures.txt", "bound something else"), "both draws bound the same");
    CHECK(file_has("textures.txt", "mip levels of the 1x texture 64x64: 7 levels (made by GenerateMips)"), "the mip levels are listed");
    {
        static const char *const L[7] = { "0001_1x_level00.png", "0001_1x_level01.png", "0001_1x_level02.png", "0001_1x_level03.png",
                                          "0001_1x_level04.png", "0001_1x_level05.png", "0001_1x_level06.png" };
        int ok = 1;
        for (int i = 0; i < 7; i++) ok &= exists(L[i]) && png_ok(L[i]);
        CHECK(ok, "a whole PNG of every level, 64x64 down to 1x1");
    }
    CHECK(file_has("textures.txt", "level 1 same within the box check 32x32") && file_has("textures.txt", "level 6 same within the box check 1x1")
          && !file_has("textures.txt", "level 1 DIFFERS") && !exists("0001_1x_level01_cpubox.png"), "GenerateMips matches the CPU box on this GPU");
    CHECK(file_has("report.txt", "Mip levels: 0 levels DIFFER") && file_has("report.txt", "none skipped for the budget"), "the report counts levels and skips");

    /* 2. memory overwritten between two draws of the recorded frame */
    CHECK(start("2_memory_changed") == 0, "the request is taken");
    flip();
    draw_sprite();
    fill_texture(1);                                       /* the game writes the texture again */
    draw_sprite();                                         /* checked this frame already: the old upload is drawn */
    flip();
    CHECK(g_done == 1 && g_textures == 2 && g_differ == 1, "the changed memory shows as one differing row (%d, %d, %d)", g_done, g_textures, g_differ);
    CHECK(file_has("textures.txt", "#2 DIFFERS") && file_has("textures.txt", "memory hash DIFFERS"), "row 2 differs by its hash");
    CHECK(file_has("textures.txt", "this frame: not checked again"), "and says the cache checked it this frame");
    CHECK(exists("0002_memory_1x.png") && exists("0002_gpu_1x.png") && png_ok("0002_gpu_1x.png"), "both pictures of row 2");
    CHECK(!exists("0001_memory_1x.png"), "none of row 1");

    draw_sprite(); flip();                                 /* the next frame decodes the new pixels */

    /* 3. the GPU copy spoiled, memory the same */
    CHECK(d3d11_test_spoil_gpu() == 1, "one cached texture spoiled");
    CHECK(start("3_gpu_spoiled") == 0, "the request is taken");
    flip();
    draw_sprite();
    flip();
    CHECK(g_done == 1 && g_textures == 1 && g_differ == 1, "the spoiled GPU copy differs (%d, %d, %d)", g_done, g_textures, g_differ);
    CHECK(file_has("textures.txt", "memory hash same") && file_has("textures.txt", "GPU 1x DIFFERS from a fresh decode: 1 pixels, first at 0,0"),
          "found by the pixels only: 1 pixel at 0,0");

    /* 5. one mip level spoiled on the GPU, level 0 and memory the same */
    fill_texture(4); draw_sprite(); flip();               /* decoded again: its levels made anew */
    CHECK(d3d11_test_spoil_mip(2) == 1, "level 2 of one cached texture spoiled");
    CHECK(start("5_mip_spoiled") == 0, "the request is taken");
    flip(); draw_sprite(); flip();
    CHECK(g_done == 1 && g_differ == 0, "memory and level 0 still match (%d)", g_differ);
    CHECK(file_has("textures.txt", "level 2 DIFFERS 16x16") && file_has("textures.txt", "level 1 same within"), "only level 2 DIFFERS");
    CHECK(exists("0001_1x_level02.png") && exists("0001_1x_level02_cpubox.png") && png_ok("0001_1x_level02_cpubox.png"), "the GPU's and the CPU's level 2");
    CHECK(file_has("report.txt", "Mip levels: 1 levels DIFFER"), "the report counts it");

    /* 6. the PNG budget too small for every level: the smallest are dropped first */
    fill_texture(5); draw_sprite(); flip();
    d3d11_test_snap_budget(480ull * 272 * 4 + 272 * 6 + 64 + 20000);   /* the screenshot + 20 KB: level 0 (16.4 KB) fits, not all */
    CHECK(start("6_budget") == 0, "the request is taken");
    flip(); draw_sprite(); flip();
    d3d11_test_snap_budget(190ull << 20);
    CHECK(g_done == 1, "done");
    CHECK(exists("0001_1x_level00.png") && exists("0001_1x_level01.png") && !exists("0001_1x_level02.png") && !exists("0001_1x_level03.png")
          && !exists("0001_1x_level06.png"), "levels 0 and 1 kept, levels 2 to 6 (the smallest) dropped");
    CHECK(file_has("report.txt", "MIP LEVEL PICTURES SKIPPED") && file_has("textures.txt", "not saved (the PNG budget; the smallest levels dropped first):")
          && file_has("textures.txt", "level 6 same within"), "report.txt says so; the checks of dropped levels stay");

    /* 4. TEXTURE SCALING: the 4x copy against xBR of memory */
    texscale_enable(1);
    for (int i = 0; i < 130; i++) flip();                  /* past SCALE_SETTLE: the rewrites above no longer count as "changing" */
    fill_texture(2);
    int scaled = 0;
    for (int i = 0; i < 300 && !scaled; i++) {
        draw_sprite(); flip();
        Sleep(10);
        if (i % 20 == 19) {                                /* look through a snapshot whether it is upscaled yet */
            start("4_probe"); flip(); draw_sprite(); flip();
            scaled = file_has("textures.txt", "4x xBR copy made on the CPU");
        }
    }
    CHECK(scaled, "the texture was upscaled 4x within 3 s");
    if (scaled) {
        CHECK(start("4_upscaled") == 0, "the request is taken");
        flip(); draw_sprite(); flip();
        CHECK(g_done == 1 && g_differ == 0, "the 4x copy matches xBR of a fresh decode (differ %d)", g_differ);
        CHECK(file_has("textures.txt", "GPU 4x same as xBR 4x of a fresh decode"), "compared at 4x");
        CHECK(file_has("textures.txt", "bound at draw 1: the cache entry's srv (its 4x copy)") && exists("0001_4x_level00.png")
              && file_has("textures.txt", "mip levels of the 4x texture 256x256: 9 levels"), "the 4x copy is what is bound, with its 9 levels");
        CHECK(!file_has("textures.txt", "level 1 DIFFERS") && !file_has("textures.txt", "level 8 DIFFERS") && file_has("textures.txt", "level 8 same within"),
              "no level of the 4x copy differs from the CPU box");
        CHECK(start("4_upscaled_changed") == 0, "the request is taken");
        flip(); draw_sprite(); fill_texture(3); draw_sprite(); flip();   /* memory changed under the 4x copy, within the frame */
        CHECK(g_done == 1 && g_differ == 1 && exists("0002_gpu_4x.png") && exists("0002_memory_4x.png"),
              "memory changed under a 4x copy: one row differs, with both 4x pictures (%d)", g_differ);
    }

    psp_mem_free();
    printf(failures ? "test_d3d_snapshot: %d of %d checks failed\n" : "test_d3d_snapshot: %d checks, 0 failed\n", failures ? failures : checks, checks);
    return failures ? 1 : 0;
}
