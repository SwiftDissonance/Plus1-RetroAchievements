#ifndef PSPRECOMP_SECRETS_H
#define PSPRECOMP_SECRETS_H
/* The 16-byte save keys this run has seen: the ones from keys\psp_keys.txt and the game's own
 * (from its savedata requests). Kept only so that crash reports can leave them out.
 * MIT License (see LICENSE at the repository root). */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Remembers a key (all zeros and repeats are ignored). `game`: it came from the game itself. */
void psp_secret_add(const uint8_t key[16], int game);
int  psp_secret_game_known(void);   /* the game's own save key has been seen */
void psp_secret_forget(void);

/* Copies src[0..len) to dst with every known key zeroed. `before` and `after` bytes of src outside
 * the range are readable: a key that only partly lies in the range is found too. Keys are matched
 * at any alignment, as stored and with the bytes of each word reversed. Returns the matches. */
unsigned psp_secret_copy(uint8_t *dst, const uint8_t *src, size_t len, size_t before, size_t after);

#ifdef __cplusplus
}
#endif
#endif
