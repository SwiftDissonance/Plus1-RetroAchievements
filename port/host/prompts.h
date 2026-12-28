/* Button prompts that follow CIRCLE/CROSS (the settings menu's swap): with
 * the swap on, the game's Circle and Cross symbols trade places -- in its
 * button-badge texture, its round button icons (the online windows) and its
 * text (psp_font_set_prompt_swap). See prompts.c. */
#ifndef PSP2I_PROMPTS_H
#define PSP2I_PROMPTS_H

#include <stdint.h>
#include <psprecomp/render.h>

void prompts_set_swap(int on);
int  prompts_swap(void);

/* The texture st names, decoded as st->tex_w x st->tex_h RGBA8 in px: Circle
 * and Cross exchanged when it is one of the game's prompt textures and the
 * swap is on. Returns 1 if it changed px. */
int  prompts_fix_texture(const psp_gpu_state *st, uint32_t *px);

#endif
