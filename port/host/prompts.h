/* Button prompts that follow CIRCLE/CROSS (the settings menu's swap): with
 * the swap on, the game's Circle and Cross symbols trade places -- in its
 * button-badge texture, its round button icons (the online windows) and its
 * text (psp_font_set_prompt_swap). And that show the buttons in the player's
 * hands (prompts_set_icons): on other controllers than the PlayStation's, and on
 * the keyboard, their pictures replace the game's. See prompts.c. */
#ifndef PSP2I_PROMPTS_H
#define PSP2I_PROMPTS_H

#include <stdint.h>
#include <psprecomp/render.h>

void prompts_set_swap(int on);
int  prompts_swap(void);

/* The picture (icons.h) for each of the PSP's buttons; 0: the game's own stays. Returns 1 when that changes
 * anything: the prompt textures are then to be made again (gl_ge_textures_refresh, d3d11_textures_refresh). */
enum { PB_CIRCLE, PB_CROSS, PB_TRIANGLE, PB_SQUARE, PB_L, PB_R, PB_START, PB_SELECT, PB_N };
int  prompts_set_icons(const int icon[PB_N]);

/* The texture st names, decoded as st->tex_w x st->tex_h RGBA8 in px, with its prompts as they should be.
 * Returns which of the game's prompt textures it is, and how bright (for prompts_draw), or 0: none. */
uint32_t prompts_fix_texture(const psp_gpu_state *st, uint32_t *px);
/* The same pictures once more on a larger version of that texture (upscaled, or a texture pack's), w x h, where
 * they get sharp. Returns 1 if it drew any. */
int  prompts_draw(uint32_t sheet, uint32_t *px, int w, int h);

/* The game's text: the hook that shows the same buttons there (the game writes Circle, Cross, Triangle and
 * Square as symbols, L and R as letters before the word "button"). */
void prompts_text_init(void);
int  prompts_text_on(void);         /* the game built here has that hook's place */
/* The letter to draw for s[at] (0-terminated UTF-16): itself, or a private one that is the picture of the button. */
uint16_t prompts_letter(const uint16_t *s, int at);
#endif
