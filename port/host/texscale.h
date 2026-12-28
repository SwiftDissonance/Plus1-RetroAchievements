/* Texture upscaling: the game's own textures, smoothed to 4x their size, as
 * PPSSPP's texture scaling does (its 4xBRZ), for the textures an HD pack does
 * not replace -- the HUD, menus and text above all. See texscale.c. */
#ifndef PSP2I_TEXSCALE_H
#define PSP2I_TEXSCALE_H

#include <stdint.h>

/* w x h RGBA8 in, 2w x 2h RGBA8 out (caller frees), or NULL. xBR level 2. */
uint8_t *texscale_xbr2(const uint8_t *rgba, int w, int h);
/* The same twice: 4w x 4h. */
uint8_t *texscale_xbr4(const uint8_t *rgba, int w, int h);
/* xBR's edge dominance x 100 (texscale.c): 100 for textures (the CPU path),
 * 200 for glyph sheets (the GPU passes in d3d11.c and gl_ge.c, which match the
 * CPU byte for byte at any value). PSP2I_XBR_DOMINANCE and
 * PSP2I_XBR_GLYPH_DOMINANCE (1.00 .. 8.00) override them for tuning. */
int texscale_xbr_dominance(int glyph);
/* The weight (of 256) of xBR's tip blend, the faint pixel it puts in a corner
 * (PSP2I_XBR_TIP / PSP2I_XBR_GLYPH_TIP override it for tuning). */
int texscale_xbr_tip(int glyph);
/* The weight (of 256) of the plain corner blend a non-dominant edge gets; 0 =
 * none (one level: R gates every blend). PSP2I_XBR_CORNER /
 * PSP2I_XBR_GLYPH_CORNER override it for tuning. */
int texscale_xbr_corner(int glyph);

/* A glyph sheet: a font's glyph cache (the game's text, 0x09190CC0). Every
 * texel that shows has the same colour, the letters are in the alpha with
 * anti-aliased edges one texel wide (nearly all partial texels touch a
 * transparent one) and the alpha reaches near full. The game adds letters to
 * it as text appears, so the renderers upscale it on the GPU at once with the
 * same xBR (XBR_SRC in d3d11.c, XBR_FS in gl_ge.c) instead of in the
 * background: no soft text for the ~50 ms the CPU takes. 1 if it is one. */
int texscale_glyph_sheet(const uint8_t *rgba, int w, int h);

/* In the background (worker threads): texscale_submit copies a w x h RGBA
 * texture (up to 512 x 512) and returns a ticket, or -1 (off, too big, the
 * table full). texscale_poll: the 4x image and its size once made (valid
 * until texscale_release); NULL with *w = -1 while it is being made; NULL
 * with *w = 0 if it failed. Every ticket must be released (also unfinished
 * ones: the work is then thrown away). */
void texscale_enable(int on);            /* TEXTURE SCALING (Plus1.ini texture_scaling=) */
int  texscale_enabled(void);
int  texscale_submit(const uint8_t *rgba, int w, int h);
const uint8_t *texscale_poll(int ticket, int *w, int *h);
void texscale_release(int ticket);
void texscale_stats(uint64_t *done, uint64_t *refused);

#endif
