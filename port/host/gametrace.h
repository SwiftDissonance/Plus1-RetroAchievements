#ifndef PSP2I_GAMETRACE_H
#define PSP2I_GAMETRACE_H

/* Dev aid (not in prod): F5 counts the game's function calls over a window and saves its RAM. */
void gametrace_init(const char *dir);
void gametrace_key(void);
void gametrace_vblank(void);

#endif
