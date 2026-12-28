#ifndef PSP2I_HUD_SIZE_H
#define PSP2I_HUD_SIZE_H

#include <stdint.h>

/* hud_size= (HUD > HUD SIZE): how large the HUD is during play, in percent. 100 = the game's own. */
#define HUD_PCT_MIN 50

void hud_size_init(int pct);      /* after bubble_size_init */
void hud_size_set(int pct);       /* at once */

/* HIDE HUD (HUD > HIDE HUD, F4): the HUD, the speech bubbles and what the game writes into the world (damage,
 * chains, the lock-on marker, names of places) are not drawn. Menus, windows and dialogue are. Never saved. */
void hud_hide_set(int on);
int  hud_hidden_class(uint32_t window_class);   /* one of those? */

/* multiplier_text= (HUD > MULTIPLIER TEXT): 0 = "Drop Multiplier 200%" and "XP Multiplier 500%" in a mission are not
 * written. Only the text: the multipliers themselves count as always. */
void hud_multipliers_set(int on);

/* mission_timer= (HUD > TIMER): 0 = the timer of a mission is not drawn. It counts as always. */
void hud_timer_set(int on);

/* Which corner of the screen (or middle of an edge) a window of the HUD keeps to, by its class; 0 = not a part of the HUD. */
int  hud_corner(uint32_t window_class, float *x, float *y);

#endif
