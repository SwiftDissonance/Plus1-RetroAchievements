/* The achievements' pictures from RetroAchievements: each fetched once, when it is first to be shown,
 * and kept in a folder (<dir>/ra_badges). Until it is there, or when it cannot be had, the menu draws
 * its own sign (ui_badge). badge_get and badge_step are for the game thread.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_BADGES_H
#define PSP2I_BADGES_H

#include <stdint.h>

#include <rl_retroachievements.h>

#define BADGE_SIZE 64    /* pictures are handed out as 64 x 64, 0xAARRGGBB */

/* fetch: as rl_ra_set_http's; user_agent: sent along. */
void badge_init(const char *dir, rl_ra_http_fn fetch, void *ud, const char *user_agent);
/* The picture, or NULL: not there (yet; asked for). */
const uint32_t *badge_get(const char *url);
/* Once a frame: takes what arrived. Returns how many pictures there are now (more: draw again). */
int  badge_step(void);
void badge_shutdown(void);

/* For the tests: the file name kept for a picture's address; 0 when it is not one we ask for. */
int  badge_file(const char *url, char *out, int cap);

#endif
