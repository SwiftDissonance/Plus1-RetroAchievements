#ifndef PSP2I_DLC_NOTICE_H
#define PSP2I_DLC_NOTICE_H

/* A save with downloaded items whose files are not installed: says so on screen and in the game log.
 * The game looks for the file of every such item when it sets a character up, and goes on without the
 * ones it does not find. Only files missed during that look count. */
void dlc_notice_init(void);
/* A line of the memory stick log (gamelog.c): "sceIoOpen(<file>, <flags>) -> not found" and others. */
void dlc_notice_line(const char *line);

#endif
