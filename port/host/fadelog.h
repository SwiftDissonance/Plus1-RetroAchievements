#ifndef PSP2I_FADELOG_H
#define PSP2I_FADELOG_H

/* Dev aid (not in prod): PSP2I_FADE_LOG=1 logs who starts, ends and draws the game's full-screen
 * fades, and when a speech bubble shows without its text (fadelog.c). */
void fadelog_init(const char *dir);
void fadelog_vblank(void);

#endif
