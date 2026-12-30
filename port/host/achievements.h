/* RetroAchievements (docs/retroachievements.md), in casual mode: the game's existing set, checked on
 * the PSP's memory every vblank by the RecompAchievements SDK (third_party/recomp_achievements).
 * Nothing goes over the network until the player signs in (F1 > RETROACHIEVEMENTS).
 * Every call is for the game thread. MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ACHIEVEMENTS_H
#define PSP2I_ACHIEVEMENTS_H

#include "menu.h"

#include <stddef.h>
#include <stdint.h>

#include <rl_retroachievements.h>

/* Once at start. profile_dir: where the sign-in is remembered (retroachievements.json: a token, never the
 * password). iso: the player's disc image, which tells RetroAchievements the game ("" none: not identified). */
void ach_init(const char *profile_dir, const char *iso, void (*log)(const char *fmt, ...));
void ach_vblank(void);
void ach_reboot(void);      /* the game was booted again: its memory starts over */
void ach_shutdown(void);

/* Why the rules are not checked now ("" they are): plugins or a server's rates change the game. */
enum { ACH_PAUSE_NONE, ACH_PAUSE_PLUGINS, ACH_PAUSE_RATES };
void ach_pause(int why);

/* The settings page: what it shows, and what it asks for (net_changed: MENU_RA_SIGN). */
void ach_to_menu(menu_state *m);
void ach_from_menu(menu_state *m);
void ach_list_refresh(void);

/* Progress and challenge lines, bottom left. */
void ach_draw(menu_image *im, int hud);
/* Whether ach_draw has anything to draw: 2 while it moves. */
int  ach_drawing(int hud);
int  ach_badges(void);      /* how many of their pictures are there: more than before, draw again */

/* For the tests. */
void ach_fetch_with(rl_ra_http_fn fetch);   /* before ach_init: the pictures' requests, else the SDK's own */
uint32_t ach_read(uint32_t address, uint8_t *buffer, uint32_t n, void *ud);   /* RetroAchievements' address: from the start of the PSP's RAM */
void ach_version(const char *release, char *out, size_t cap);                 /* "Plus2" -> "2" */
void ach_ascii(const char *utf8, char *out, size_t cap);

#endif
