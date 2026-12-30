#ifndef PSP2I_NOTICE_H
#define PSP2I_NOTICE_H

#include "menu.h"

#include <stdint.h>

/* Short messages for the player at the top of the screen, a few seconds each (saves, keys,
 * texture packs). Any thread may post; the same text again only extends its time. */
void notice_post(const char *text, unsigned ms);
/* The same in a colour (0xRRGGBB; notice_post's is 0xFFD040): the server's announcements, kicks and
 * refusals. Characters the overlay's font has no glyph for (outside printable ASCII) show as '?'. */
void notice_post_rgb(const char *text, unsigned ms, uint32_t rgb);
void notice_draw(menu_image *im, int top);
int  notice_showing(void);   /* how many now */

#endif
