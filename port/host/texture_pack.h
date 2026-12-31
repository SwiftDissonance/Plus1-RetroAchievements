#ifndef PSP2I_TEXTURE_PACK_H
#define PSP2I_TEXTURE_PACK_H

/* Texture packs in PPSSPP's format (its published documentation, "Creating texture
 * replacement packs"): <pack>/textures.ini and the images it names. The renderers ask for
 * the pack's image of each texture the game uploads; images are decoded off the render
 * thread, newest requests first, and drawn once ready (the game's own texture until then). */

#include <stddef.h>
#include <stdint.h>
#include <psprecomp/render.h>

#define TPACK_LEVELS 16

/* Finds the pack (PSP2I_TEXTURE_PACK_DIR, then <game>\TEXTURES\NPJH50332, <game>\memstick\PSP\
 * TEXTURES\NPJH50332, the port's memory stick's PSP\TEXTURES\NPJH50332: the first with a
 * textures.ini), reads it and starts the loader. `enabled` 0: nothing is loaded. Logs the
 * pack's folder and its numbers. Returns 1 with a pack. */
int  tpack_init(const char *game_dir, int enabled);
void tpack_shutdown(void);          /* the exit log line; stops the loader */
int  tpack_on(void);
int  tpack_images(void);           /* how many images the pack names (ids 0..n-1) */

/* The pack's image for the texture the GE has bound now (its state `st`), or -1. It hashes
 * the texture: call it when the renderer decodes the texture, not at every draw. An image
 * the pack names but its folder lacks gives -1: the game's texture is drawn (and upscaled)
 * as without a pack. An image no larger than the game's texture (tpack_smooth_image) is
 * smoothed to 4x as it loads, when texture scaling is on. */
int  tpack_find(const psp_gpu_state *st);
/* The same lookup without counting it or writing the probe (the snapshot key, d3d11.c). */
int  tpack_find_quiet(const psp_gpu_state *st);

typedef struct {
    int      levels;
    uint32_t w[TPACK_LEVELS], h[TPACK_LEVELS];
    const uint8_t *rgba[TPACK_LEVELS];   /* RGBA8, rows of w * 4 bytes */
    size_t   bytes;                          /* all levels */
} tpack_pixels;

/* Render thread, for an image it has no texture of yet, at each draw that wants it: 1 with the
 * pixels to upload (they stay valid until tpack_uploaded()), 0 to draw the game's own texture
 * this time (still loading), -1 never (no file, or it failed to load). `frame`: the renderer's
 * frame (flip) count. The renderer uploads the pixels in slices, within each frame's allowance
 * (tpack_upload_allowance / tpack_upload_spent), and draws the game's texture until done. */
int  tpack_want(int id, uint64_t frame, tpack_pixels *px);
size_t tpack_upload_allowance(uint64_t frame);   /* bytes this frame may still upload */
void tpack_upload_spent(size_t bytes);
void tpack_uploaded(int id, size_t gpu_bytes);   /* all of it is up: the decoded copy is dropped */
void tpack_drawn(int id, uint64_t frame);         /* the replacement was drawn */
/* An image whose texture the renderer should release now (least recently drawn, over the GPU
 * budget, not drawn this frame), or -1. */
int  tpack_evict(uint64_t frame);
void tpack_forget(int id);                       /* its texture was released although it was not evicted */
/* [filtering] for the image's key: 0 the game's choice, 1 nearest, 2 linear. */
int  tpack_filter(int id);

/* Tests: the ini parser and the key lookup without a renderer. */
typedef struct { uint32_t addr, clut, data; } tpack_key;
int  tpack_load_dir(const char *dir);             /* returns the number of entries, or -1 */
int  tpack_lookup_key(tpack_key k);              /* image id or -1 */
/* As the renderers match a texture: image id, -1 none, -2 several palettes for its data. */
int  tpack_match(tpack_key k, int has_clut);
const char *tpack_image_path(int id);
int  tpack_image_present(int id);
/* 1: a w x h pack image replacing a game_w x game_h texture is no larger (both sides), so
 * the loader smooths it to 4x (texture_scaling=on), as the game's own textures are. */
int  tpack_smooth_image(uint32_t w, uint32_t h, uint32_t game_w, uint32_t game_h);
/* The key of a texture from its bytes (texture_pack.c says how it was found): data = the low 32
 * bits of XXH64(data, seed 0xBACD7814); clut = the size code log2(w) | log2(h) << 8 without a
 * CLUT (clut NULL); with one, that code ^ (0xC5000000 | clut_mode) ^ XXH32(clut, clut_len,
 * seed 0xC0108888), clut_len the bytes the last CLUT load copied (0: not known, the part is 0).
 * clut_mode: the GE's CMODE parameter (register 0xC5, 24 bits). */
tpack_key tpack_key_of(const uint8_t *data, uint32_t data_len, const uint8_t *clut, uint32_t clut_len,
                           uint32_t clut_mode, uint32_t addr, uint32_t w, uint32_t h);

#endif
