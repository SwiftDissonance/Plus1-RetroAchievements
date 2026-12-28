#ifndef PSP2I_SAVES_H
#define PSP2I_SAVES_H

/* Saves, at start (after the game's file system is set up):
 *  - the runtime's save messages go to the game log and on screen (notice.c);
 *  - the save folders an earlier install kept next to the game exe (<game folder>\NPJH50332...)
 *    are copied onto this port's memory stick (GameData\ms\PSP\SAVEDATA, or --ms), unless the
 *    port's own copy is as new or newer. Before the port's copy is replaced it goes to a new
 *    backup folder (ms\PSP\SAVEDATA_BACKUP). The old folder is never changed. */
void saves_init(const char *game_dir);

/* The import alone, for tests: `game_dir` holds the old folders, `savedata` is the port's
 * SAVEDATA folder. Returns how many folders were copied in. */
int saves_import(const char *game_dir, const char *savedata);

#endif
