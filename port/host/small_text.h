#ifndef PSP2I_SMALL_TEXT_H
#define PSP2I_SMALL_TEXT_H

/* Text drawn smaller than the game's (small_text.c): the speech bubbles and the HUD use it.
 * Between begin and end, every letter and icon the game puts on its lists is scaled in place: the point
 * (from_x, from_y) comes to lie on (to_x, to_y), everything around it scaled by pct percent. */
void  small_text_init(void);
void  small_text_begin(float from_x, float from_y, float to_x, float to_y, int pct);
void  small_text_end(void);
void  small_text_drop(int on);     /* 1: the letters and icons put on the lists until 0 are not drawn at all */

float scale_map(float p, float from, float to, float scale);   /* the point p, scaled around `from`, which comes to lie on `to` */

#endif
