
#ifndef PSPRECOMP_FONT_H
#define PSPRECOMP_FONT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *data;
    size_t size;
    int32_t revision;
    int32_t map_len, ptr_len, map_bpe, ptr_bpe;
    uint32_t first_glyph, last_glyph;
    uint32_t max_glyph_w, max_glyph_h;
    const uint8_t *tab[4];
    int tab_len[4];
    const uint8_t *map, *ptrs, *glyphs;
    size_t glyphs_size;
} psp_pgf;

typedef struct {
    int w, h, left, top;
    int flags, shadow_flags, shadow_id;
    int32_t dimension[2], x_adjust[2], y_adjust[2], advance[2];
    uint64_t bitmap_bit;
} psp_pgf_glyph;

int psp_pgf_parse(psp_pgf *f, const uint8_t *data, size_t size);
int psp_pgf_find(const psp_pgf *f, uint32_t code, psp_pgf_glyph *g);
int psp_pgf_decode(const psp_pgf *f, const psp_pgf_glyph *g, uint8_t *out);
uint32_t psp_pgf_bits(const uint8_t *base, size_t limit_bytes, uint64_t pos, int n);

typedef int (*psp_font_host_fn)(uint32_t code, psp_pgf_glyph *g, uint8_t *px, size_t cap);

void psp_font_set_host(psp_font_host_fn fn);
/* Circle (U+25CB) and Cross (U+00D7) in the game's text drawn as each other
 * (the host's CIRCLE/CROSS swap, so its button prompts match the buttons). */
void psp_font_set_prompt_swap(int on);
/* Letters of the host's own (private codes): returns the letter whose measures such a code has, 0 when it is none.
 * With px: also its picture, w x h, 0 to 15 each. */
typedef uint32_t (*psp_font_icon_fn)(uint32_t code, uint8_t *px, int w, int h);
void psp_font_set_icons(psp_font_icon_fn fn);

#ifdef __cplusplus
}
#endif

#endif
