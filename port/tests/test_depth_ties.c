/* Text on a speech bubble (2026-12-23): the game draws the bubble as strips and its letters as
 * sprites at the very same depth, and the PSP's whole-number depth lets "nearer or equal" pass.
 * Here the same through the Direct3D 11 renderer (test_depth_ties_gl: the OpenGL one) on a hardware device, fed by the real GE: in 96
 * cells, each at its own depth, a grey strip that writes depth, then a sprite that does not.
 *  1. At the same depth every sprite must be there.
 *  2. One whole depth step behind the strip none may be.
 * MIT License (see LICENSE at the repository root). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "psprecomp/hle.h"
#include "psprecomp/render.h"
#include "psprecomp/mem.h"
#include "psprecomp/cpu.h"

#include <stdio.h>
#include <string.h>

#ifdef DEPTH_TIES_GL
#include "gl_ge.h"
#define NAME "test_depth_ties_gl"
static int start(void) { return gl_platform_init() != 0 || gl_ge_init() != 0; }
#define present gl_ge_present
#else
int d3d11_init(void);
int d3d11_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h);
int present_device(void **dev, void **ctx) { (void)dev; (void)ctx; return -1; }
#define NAME "test_depth_ties"
#define start d3d11_init
#define present d3d11_present
#endif
void gamelog_note(const char *fmt, ...) { (void)fmt; }

#define FB    0x04000000u
#define ZB    0x04110000u
#define LIST  0x08800000u
#define VERTS 0x08820000u
#define COLS 12
#define CELLS 96

static uint32_t g_pc, g_vtx;
static void cmd(uint8_t op, uint32_t arg) { psp_write32(LIST + g_pc, ((uint32_t)op << 24) | (arg & 0xFFFFFF)); g_pc += 4; }
static void cmdf(uint8_t op, float f) { uint32_t u; memcpy(&u, &f, 4); cmd(op, u >> 8); }
static uint32_t call(uint32_t nid, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    psp_cpu.r[PSP_REG_A0] = a0; psp_cpu.r[PSP_REG_A1] = a1; psp_cpu.r[PSP_REG_A2] = a2; psp_cpu.r[PSP_REG_A3] = a3;
    psp_hle_call(nid);
    return psp_cpu.r[PSP_REG_V0];
}

/* A corner at screen pixel px, py and distance w (view space, looking down -z). */
static void corner(float px, float py, float w, uint32_t colour) {
    psp_write32(g_vtx, colour);
    psp_write_f32(g_vtx + 4, (px - 240.0f) / 240.0f * w);
    psp_write_f32(g_vtx + 8, -(py - 136.0f) / 136.0f * w);
    psp_write_f32(g_vtx + 12, -w);
    g_vtx += 16;
}

static void prim(uint32_t type, uint32_t n, uint32_t at) {
    cmd(0x10, (at >> 8) & 0xFF0000);
    cmd(0x01, at & 0xFFFFFF);
    cmd(0x04, (type << 16) | n);
}

static uint32_t g_out[480 * 272];
/* The cells whose sprite shows; the sprite is `behind` depth steps farther than its strip. */
static int shown(float first, float step, float behind) {
    static const float ID3[12] = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
    static const float PROJ[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -1, 0, 0, -1, 0 };   /* the game's 2D layer: z -1, w = distance */
    g_pc = 0;
    g_vtx = VERTS;
    cmd(0x9C, FB & 0xFFFFFF); cmd(0x9D, ((FB >> 8) & 0xFF0000) | 512); cmd(0xD2, 3);
    cmd(0x9E, ZB & 0xFFFFFF); cmd(0x9F, ((ZB >> 8) & 0xFF0000) | 512);
    cmd(0x15, 0); cmd(0x16, (271u << 10) | 479u);
    cmd(0xD4, 0); cmd(0xD5, (271u << 10) | 479u);
    cmd(0x3A, 0); for (int i = 0; i < 12; i++) cmdf(0x3B, ID3[i]);
    cmd(0x3C, 0); for (int i = 0; i < 12; i++) cmdf(0x3D, ID3[i]);
    cmd(0x3E, 0); for (int i = 0; i < 16; i++) cmdf(0x3F, PROJ[i]);
    cmdf(0x42, 240.0f); cmdf(0x43, -136.0f); cmdf(0x44, -27635.0f);
    cmdf(0x45, 2048.0f); cmdf(0x46, 2048.0f); cmdf(0x47, 37635.0f);
    cmd(0x4C, (2048u - 240u) << 4); cmd(0x4D, (2048u - 136u) << 4);
    cmd(0xD6, 0); cmd(0xD7, 0xFFFF);
    cmd(0x17, 0); cmd(0x1D, 0); cmd(0x1E, 0); cmd(0x1F, 0); cmd(0x21, 0); cmd(0x22, 0); cmd(0x50, 1);
    /* clear colour and depth */
    cmd(0xD3, 1u | (7u << 8));
    cmd(0x12, (7u << 2) | (2u << 7) | (1u << 23));
    for (int i = 0; i < 2; i++) {
        psp_write32(g_vtx + (uint32_t)i * 12, 0xFF000000u);
        psp_write16(g_vtx + (uint32_t)i * 12 + 4, (uint16_t)(i * 480)); psp_write16(g_vtx + (uint32_t)i * 12 + 6, (uint16_t)(i * 272));
        psp_write16(g_vtx + (uint32_t)i * 12 + 8, 0);
    }
    prim(6, 2, g_vtx);
    g_vtx += 32;
    cmd(0xD3, 0);
    cmd(0x23, 1); cmd(0xDE, 7);                      /* depth test: nearer or equal */
    cmd(0x12, (7u << 2) | (3u << 7));                /* 8888 colour, float position, transformed */
    for (int i = 0; i < CELLS; i++) {
        const float x = (float)(i % COLS) * 40.0f + 1.3f, y = (float)(i / COLS) * 34.0f + 1.7f;
        const float w = first + step * (float)i;
        const float far_w = 1.0f / (1.0f / w - behind / 27635.0f);
        uint32_t at = g_vtx;
        corner(x + 3.0f, y, w, 0xFF808080u); corner(x, y + 30.0f, w, 0xFF808080u);
        corner(x + 37.0f, y, w, 0xFF808080u); corner(x + 34.0f, y + 30.0f, w, 0xFF808080u);
        cmd(0xE7, 0); prim(4, 4, at);
        at = g_vtx;
        corner(x + 9.0f, y + 6.0f, far_w, 0xFF0000FFu); corner(x + 25.0f, y + 24.0f, far_w, 0xFF0000FFu);
        cmd(0xE7, 1); prim(6, 2, at);
    }
    cmd(0xE7, 0); cmd(0x0F, 0); cmd(0x0C, 0);
    for (int k = 0; k < 8; k++) {                    /* the picture comes back some frames later */
        call(0xAB49E76A, LIST, 0, 0, 0);
        call(0x289D82FE, FB, 512, 3, 1);
        present(FB, 512, 3, g_out, 480, 272);
        Sleep(10);
    }
    int n = 0, strips = 0;
    for (int i = 0; i < CELLS; i++) {
        const int x = (i % COLS) * 40 + 17, y = (i / COLS) * 34 + 16;
        int red = 0;                                 /* every pixel looked at must be the sprite's */
        for (int dy = -6; dy <= 6; dy++) for (int dx = -5; dx <= 5; dx++) {
            const uint32_t c = g_out[(y + dy) * 480 + x + dx] & 0xFFFFFF;
            red += c == 0x0000FF || c == 0xFF0000;
        }
        n += red == 13 * 11;
        const uint32_t s = g_out[(y - 11) * 480 + x] & 0xFF;
        strips += s > 0x70 && s < 0x90;
    }
    if (strips != CELLS) { printf("only %d of %d strips drawn: the test itself is broken\n", strips, CELLS); return -1; }
    return n;
}

int main(void) {
    if (psp_mem_init() != 0) return 1;
    psp_cpu_reset();
    psp_hle_init();
    psp_cpu.r[PSP_REG_SP] = 0x08F00000u;
    if (start() != 0) { printf(NAME ": no device here: nothing tested\n"); return 1; }
    psp_gpu_set_gpu_transform(1);
    int failures = 0;
    static const float STEP[3] = { 1.0f, 0.37f, 2.13f };
    for (int k = 0; k < 3; k++) {
        const int same = shown(30.0f, STEP[k], 0.0f), behind = shown(30.0f, STEP[k], 1.0f);
        printf("depths from 30 in steps of %.2f: same depth, %d of %d sprites whole; one step behind, %d\n", STEP[k], same, CELLS, behind);
        failures += same != CELLS;
        failures += behind != 0;
    }
    printf(NAME ": 6 checks, %d failures\n", failures);
    return failures != 0;
}
