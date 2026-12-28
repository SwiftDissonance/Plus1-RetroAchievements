#ifndef PSP2I_BOSS_FADE_H
#define PSP2I_BOSS_FADE_H

#include <stdint.h>

/* The black results screen after a boss whose death plays as a scene (boss_fade.c). */
void boss_fade_init(void (*log)(const char *fmt, ...));

/* The change itself, on the script's cells: ip is where the script goes on. The address of the
 * changed cell, or 0 when the check is not there (or is changed already). */
uint32_t boss_fade_patch(uint32_t ip, uint32_t (*read)(uint32_t), void (*write)(uint32_t, uint32_t));

#endif
