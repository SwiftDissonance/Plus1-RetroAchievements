/* PSP disc images (ISO9660), read directly: which game a disc is, where a file is on it,
 * SHA-1 of a stretch of it, and the recompiled code's hash in an EBOOT. No runtime state:
 * used by the game (voices.c, main.c, prod.c) and by the setup program (installer/). */
#ifndef PSP2I_DISCS_H
#define PSP2I_DISCS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define DISC_ID_PSP2I "NPJH-50332"   /* Phantasy Star Portable 2 Infinity */
#define DISC_ID_PSP2US "ULUS-10529"  /* Phantasy Star Portable 2, US release */

/* A disc image's ID from its UMD_DATA.BIN, in the first sectors ("NPJH-50332"):
 * 0, or -1 if it has none (or cannot be read). */
int disc_id(const char *iso, char *out, size_t cap);
/* 1 if `iso` is Phantasy Star Portable 2 Infinity (NPJH-50332). */
int disc_is_psp2i(const char *iso);

/* Where a file is in an open image, by its path on the disc ("PSP_GAME/SYSDIR/EBOOT.BIN",
 * any case): byte offset and size. 0, or -1. */
int disc_find(FILE *f, const char *path, int64_t *off, uint32_t *size);

/* SHA-1 of `size` bytes of `f` from `off`, as 40 hex digits: 0, or -1 on a short read. */
int disc_sha1(FILE *f, int64_t off, uint64_t size, char out[41]);
/* SHA-1 of `n` bytes in memory, as 20 bytes. */
void disc_sha1_mem(const void *p, size_t n, uint8_t out[20]);

/* FNV-1a 64 of the bytes an ELF maps at [lo, hi) (the recompiled code region): 0, or -1
 * if `elf` is not a plain ELF covering it (an encrypted "~PSP" EBOOT is not). */
int disc_code_hash(const uint8_t *elf, size_t len, uint32_t lo, uint32_t hi, uint64_t *hash);

/* The PSP2i EBOOT on a disc: 0 if it is a plain (decrypted) ELF whose code region hashes to
 * `want` over [lo, hi); else -1 with why in `why` ("encrypted: ...", "another version"). */
int disc_check_eboot(const char *iso, uint32_t lo, uint32_t hi, uint64_t want, char *why, size_t why_cap);

#endif /* PSP2I_DISCS_H */
