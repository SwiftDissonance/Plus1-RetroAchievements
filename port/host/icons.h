/* The pictures of buttons and keys (Kenney's, third_party/kenney), for every kind of controller.
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ICONS_H
#define PSP2I_ICONS_H

#include <stdint.h>

#define ICON_SIZE 64

enum { IC_PS5, IC_PS4, IC_PS3, IC_XBOX, IC_XBOX360, IC_SWITCH, IC_DECK, IC_KEYS, IC_KINDS };
#define IC_IS_PS(k) ((k) <= IC_PS3)

/* An icon's number, 0: there is none (the caller writes the name). An input is where it sits on the controller
 * (PADI_CROSS: the lower face button), so a Nintendo controller's lower one is B. */
int icon_of_pad(int kind, int padi);
/* sign 1: a sign for keys whose icon is a word (Space, Shift): for small places. */
int icon_of_key(unsigned vk, int sign);
/* What is written on it: "LB", "ZL", "+". */
const char *icon_pad_name(int kind, int padi);

/* ICON_SIZE x ICON_SIZE, 0xAARRGGBB. NULL for 0. */
const uint32_t *icon_picture(int icon);
/* The mean of the size x size pixels of a picture around x, y (its pixels, middles at .5). */
uint32_t icon_sample(const uint32_t *px, float x, float y, float size);
int icon_is_key(int icon);   /* a key's: square, where a button's is round */
/* Only what is on the button, as 0 to 255: the letter cut out of its disc or key (a mouse: its picture, the
 * button that is meant brightest). 0 when there is none. */
int icon_sign(int icon, uint8_t out[ICON_SIZE * ICON_SIZE]);

#endif
