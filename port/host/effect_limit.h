#ifndef PSP2I_EFFECT_LIMIT_H
#define PSP2I_EFFECT_LIMIT_H

#include <stdint.h>

/* 0 in a field = leave what the game has. */
typedef struct {
    uint32_t technics;      /* technics and other attack objects in play; the game: 30 */
    uint32_t bullets;       /* gun and bow shots in play; the game: 24 */
    uint32_t others;        /* the third list; the game: 6 */
    uint32_t heap;          /* bytes for the pictures of all effects; the game: 0x70000 */
} effect_limits;

void effect_limit_init(int log, void (*note)(const char *fmt, ...));
void effect_limit_set(const effect_limits *l);   /* before the game makes its lists: tests */
void effect_limit_report(void);

#endif
