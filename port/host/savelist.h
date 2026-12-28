#ifndef PSP2I_SAVELIST_H
#define PSP2I_SAVELIST_H

#include <stdint.h>

/* The game's draw lists, in play and while it saves, in their own memory (savelist.c). MIT License. */
void savelist_init(void);          /* installs the hooks; before the game starts */
void savelist_report(void);        /* the longest lists, for the exit report */

#define SAVELIST_SIZE 0x00200000u  /* the save-time list's room */
#define PLAYLIST_SIZE 0x00200000u  /* each of the two lists of normal play */

#ifndef PSP2I_PROD
void savelist_test(int game_room, uint32_t pad);   /* test: the game's own room; extra bytes in each save-time list */
#endif

#endif
