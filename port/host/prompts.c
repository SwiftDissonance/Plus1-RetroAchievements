/* Button prompts that follow CIRCLE/CROSS (see prompts.h).
 *
 * PSP2i draws its HUD and menu prompts ("Action Menu" with its Square badge,
 * the Circle badge by the camera arrow, ...) from one 256x256 sheet of
 * pill-shaped badges: Square, Triangle, Circle and Cross side by side, each
 * 38x20 (the sheet the PPSSPP texture packs call menu_colour). The online
 * windows (Terms of Use, Notices, the matching server's "Lobby / Counter /
 * Sign Out") take round 10x10 buttons from a 256x512 icon sheet (the packs'
 * tall_icon_sheet_colour). With the swap on, the Circle and Cross pictures
 * trade places as a sheet is decoded. A sheet is known by a hash of its raw
 * texel bytes, so its palette (highlighted or not) and its address do not
 * matter. A texture pack's replacement for a sheet is drawn as the pack has it.
 *
 * PSP2I_PROMPT_LOG=1 lists every texture of the candidate sizes once (address,
 * size, format, hash): how a sheet is found for this table. PSP2I_PROMPT_LOG=2 also
 * saves each as logs/prompt_<hash>.ppm (the decoded colours; 32 to 1024 texels a side when logging). */
#include "prompts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XXH_INLINE_ALL
#include "../third_party/xxhash/xxhash.h"

const uint8_t *psp_gpu_mem_view(uint32_t addr, uint32_t len);   /* psprecomp gpu.c */

typedef struct { int x, y, w, h; } rect;
typedef struct {
    uint32_t w, h;
    int psm;
    uint32_t hash;                     /* XXH32 (seed 0) of the raw texel bytes, bufw x h */
    rect circle, cross;                /* same size */
} prompt_sheet;

static const prompt_sheet SHEETS[] = {
    /* the badge sheet (CLUT8): Square at x 0, Triangle 52, Circle 104, Cross 156; y 32..51 */
    { 256, 256, 5, 0x90DE9125u, { 104, 32, 38, 20 }, { 156, 32, 38, 20 } },
    /* the icon sheet (CLUT8): round Circle at 147,55 and Cross at 147,67 */
    { 256, 512, 5, 0x596FE174u, { 147, 55, 10, 10 }, { 147, 67, 10, 10 } },
    /* the character creation sheet (CLUT8, the English patch's): round Circle at 129,139 and Cross at 65,139 (the
       "Select / Return / Enter" prompts at the bottom of the creation screens; found with PSP2I_PROMPT_LOG=2) */
    { 512, 256, 5, 0xB587EC55u, { 129, 139, 14, 14 }, { 65, 139, 14, 14 } },
};

static int g_swap;
void prompts_set_swap(int on) { g_swap = on != 0; }
int  prompts_swap(void) { return g_swap; }

static const uint8_t BPP[16] = { 16, 16, 16, 32, 4, 8, 16, 32, 4, 8, 8, 0, 0, 0, 0, 0 };

static uint32_t raw_hash(const psp_gpu_state *st) {
    const uint32_t bpp = BPP[st->tex_psm & 15];
    if (!bpp || !st->tex_bufw) return 0;
    const uint32_t bytes = st->tex_bufw * st->tex_h * bpp / 8;
    const uint8_t *p = psp_gpu_mem_view(st->tex_addr, bytes);
    return p ? XXH32(p, bytes, 0) : 0;
}

static void swap_rects(uint32_t *px, int w, int h, rect a, rect b) {
    if (a.x < 0 || a.y < 0 || b.x < 0 || b.y < 0 || a.x + a.w > w || b.x + b.w > w || a.y + a.h > h || b.y + b.h > h) return;
    uint32_t row[64];
    if (a.w > 64) return;
    for (int y = 0; y < a.h; y++) {
        uint32_t *ra = px + (size_t)(a.y + y) * w + a.x, *rb = px + (size_t)(b.y + y) * w + b.x;
        memcpy(row, ra, (size_t)a.w * 4);
        memcpy(ra, rb, (size_t)a.w * 4);
        memcpy(rb, row, (size_t)a.w * 4);
    }
}

int prompts_fix_texture(const psp_gpu_state *st, uint32_t *px) {
    static int log = -1;
    if (log < 0) { const char *v = getenv("PSP2I_PROMPT_LOG"); log = v ? (atoi(v) >= 2 ? 2 : 1) : 0; }
    if (!g_swap && !log) return 0;
    const int w = (int)st->tex_w, h = (int)st->tex_h;
    if (log ? (w < 32 || h < 32 || w > 1024 || h > 1024) : (w < 128 || h < 128 || w > 512 || h > 512)) return 0;
    const uint32_t hash = raw_hash(st);
    if (log) {
        static uint32_t seen[512];
        static int nseen;
        int known = 0;
        for (int i = 0; i < nseen; i++) if (seen[i] == hash) known = 1;
        if (!known && nseen < 512) {
            seen[nseen++] = hash;
            fprintf(stderr, "prompts: texture 0x%08X %dx%d psm %d bufw %u swz %d raw hash %08X\n",
                    st->tex_addr, w, h, st->tex_psm, st->tex_bufw, st->tex_swz, hash);
            if (log == 2) {
                char path[64];
                snprintf(path, sizeof path, "logs/prompt_%08X.ppm", hash);
                FILE *f = fopen(path, "wb");
                if (f) {
                    fprintf(f, "P6\n%d %d\n255\n", w, h);
                    for (int i = 0; i < w * h; i++) { const uint32_t c = px[i]; fputc((int)(c & 0xFF), f); fputc((int)(c >> 8 & 0xFF), f); fputc((int)(c >> 16 & 0xFF), f); }
                    fclose(f);
                }
            }
        }
    }
    if (!g_swap) return 0;
    for (size_t i = 0; i < sizeof SHEETS / sizeof SHEETS[0]; i++) {
        const prompt_sheet *s = &SHEETS[i];
        if ((uint32_t)w != s->w || (uint32_t)h != s->h || st->tex_psm != s->psm || hash != s->hash) continue;
        swap_rects(px, w, h, s->circle, s->cross);
        return 1;
    }
    return 0;
}
