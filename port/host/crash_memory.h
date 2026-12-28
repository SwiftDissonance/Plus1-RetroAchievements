#ifndef PSP2I_CRASH_MEMORY_H
#define PSP2I_CRASH_MEMORY_H
/* What a crash report keeps of the game's memory (Windows and Linux, no allocation).
 * No save key is ever written: every key this run has seen is zeroed (psprecomp/secrets.h), and
 * nothing of the game's memory is written before the game's own key has been seen, because a
 * copy of it could not be recognised yet.
 *
 * MIT License (see LICENSE at the repository root). */
#include <stdint.h>
#include <stdio.h>

/* The file: this header (little-endian, CRASH_MEMORY_DATA bytes with its padding), then the
 * ranges one after another: 0x08000000 (32 MB), 0x04000000 (2 MB), 0x00010000 (16 KB). Its size
 * is always the same. */
#define CRASH_MEMORY_MAGIC "IP1CRASH"
#define CRASH_MEMORY_DATA  4096L
#define CRASH_MEMORY_SIZE  (CRASH_MEMORY_DATA + 0x02000000L + 0x00200000L + 0x4000L)

/* Writes `path`. An earlier file is kept once, as <name>.old<ext>; the one before that goes.
 * 0: written. Otherwise nothing is left behind and *why says why. */
int crash_memory_save(const char *path, const char **why);

/* The registers, with a key that lies in four of them zeroed. */
void crash_memory_regs(uint32_t r[32]);

/* The bytes around each register that points into the game's memory, and the top of its stack. */
void crash_memory_text(FILE *f);

/* Zeroes the known keys in a finished file (the minidump). Returns how many; -1: not done. */
int crash_memory_clean_file(const char *path);

/* Moves `path` to <name>.old<ext> once it is larger than `limit` bytes. */
void crash_memory_rotate(const char *path, long limit);

#endif
