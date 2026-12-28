#ifndef PSP2I_ATRAC_AT3_H
#define PSP2I_ATRAC_AT3_H

#include <stdint.h>

/* What an ATRAC stream is, by who opened it (atrac_at3_kind): each has its own volume. */
enum { AT3_MUSIC, AT3_VOICE, AT3_MOVIE, AT3_KINDS };

int atrac_at3_init(const char *exedir);
void atrac_at3_set_gain(int kind, float gain);
void atrac_at3_set_duck(float gain);
/* The kind for a stream the game opens with sceAtracSetDataAndGetID from `caller` (its $ra):
 * 0x08DA2108 music, 0x08DA3110 voice clips; any other caller is music. */
int atrac_at3_kind(uint32_t caller);

#endif
