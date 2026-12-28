/* English voices: the US release's dubbed audio, played in place of the Japanese.
 * english_voices/ next to the exe holds the US story movies, laid out as the disc (the runtime
 * serves its files instead of the disc's: psp_io_set_disc_overlay), and in clips/ the US clips
 * with English sound: shop clerks, cheers and praise in missions, boss sounds, a song. The
 * runtime plays each clip in place of the PSP2i clip it replaces (psp_atrac_set_substitute,
 * the table in voices_clips.h). It is made from the US Phantasy Star Portable 2 disc image by
 * `psp2i --english-voices <US .iso>` or by the setup program (installer/). voices.c: in the
 * game; voices_make.c: making the folder, and the clip table. */
#ifndef PSP2I_VOICES_H
#define PSP2I_VOICES_H

#include <stdint.h>

/* At start. `game_dir`: the folder holding english_voices/. `on`: the english_voices=
 * setting. Returns 1 if English voices are in use, else 0. */
int voices_init(const char *game_dir, int on);
/* After voices_init: english_voices/ was there (1) or not (0). */
int voices_present(void);
/* Switch them on or off while the game runs (the settings menu): the next file the game opens
 * by name, such as the next movie, follows. Returns 1 if English voices are in use. */
int voices_set(int on);

/* Where voices_make's messages go (error: 1 for problems). NULL: stdout / stderr. */
typedef void (*voices_log)(void *user, int error, const char *line);

/* english_voices/ in `game_dir` from the US disc image (ULUS-10529), every file checked
 * against its known SHA-1; files already right are kept. 0 on success. */
int voices_make(const char *us_iso, const char *game_dir, voices_log log, void *user);
/* How many movies and clips voices_make copies. */
int voices_movie_count(void);
int voices_clip_count(void);

/* One English clip and the PSP2i clip it replaces (voices_clips.h has what each field is). */
typedef struct {
    int      us;                /* english_voices/clips/<us>.at3 */
    uint32_t us_off, us_size;   /* in the US disc's PSP_GAME/USRDIR/file.fpb */
    uint8_t  us_sha1[20];
    uint32_t jp_size;           /* the PSP2i clip: its size, */
    uint8_t  jp_key[20];        /* SHA-1 of its first min(4096, jp_size) bytes, */
    uint8_t  jp_pre[20];        /* and zero, or SHA-1 of the 0x40 disc bytes before it (one clip, two shops) */
} voices_clip;
/* The table, sorted by jp_size; *n entries. */
const voices_clip *voices_clips(int *n);

#endif /* PSP2I_VOICES_H */
