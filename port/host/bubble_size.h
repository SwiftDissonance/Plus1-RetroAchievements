#ifndef PSP2I_BUBBLE_SIZE_H
#define PSP2I_BUBBLE_SIZE_H

#include <stdint.h>

/* speech_bubbles= (HUD > SPEECH BUBBLES): how large the speech bubbles are, in percent. 100 = the game's own. */
#define BUBBLE_PCT_MIN 20

void bubble_size_init(int pct);
void bubble_size_set(int pct);    /* at once, also for the bubbles on the screen */
void bubble_hide_text(int on);    /* HIDE HUD: their texts are not drawn (hud_size.c leaves out the rest) */

#endif
