/* The game's own data, read from the player's or server owner's disc image (an ISO of PSP2i).
 *
 * Nothing of the game is in this repository: these functions unpack the disc's archives at run
 * time, and what the server keeps (item names, drop tables) is generated from the disc into the
 * data folder (docs/server-admin.md "The game's data"). How the archives are packed is described
 * in gamedata.c, found with our own tools.
 *
 * MIT License (see LICENSE at the repository root).
 */
#ifndef PSP2I_GAMEDATA_H
#define PSP2I_GAMEDATA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct p2g_disc p2g_disc;

/* Open a PSP2i disc image. NULL with the reason in `err` when it is not one. */
p2g_disc *p2g_open(const char *iso_path, char *err, size_t cap);
void p2g_close(p2g_disc *d);

/* The containers found in the archives, and where each one is in the image. */
int p2g_count(const p2g_disc *d);
int64_t p2g_offset(const p2g_disc *d, int index);

/* One container, unpacked (decrypted and decompressed), and the files it holds. */
typedef struct {
    char name[33];               /* as the game names it, e.g. "table.rel" */
    uint32_t off, size;          /* in data */
} p2g_sub;
typedef struct {
    char kind[8];                /* the container's type ("REL", "UNT", ...) */
    uint8_t *data;
    size_t len;
    p2g_sub *files;
    int nfiles;
} p2g_file;
/* 0, or -1 with the reason in `err`. Free with p2g_file_free. */
int p2g_read(p2g_disc *d, int index, p2g_file *out, char *err, size_t cap);
/* The same for a container in memory (one inside another's files: "*.nbl"). */
int p2g_unpack(const uint8_t *in, size_t len, p2g_file *out, char *err, size_t cap);
void p2g_file_free(p2g_file *f);

/* A file by its name, through the archive's index (CRC-32 of the name), unpacked. */
int p2g_read_named(p2g_disc *d, const char *name, p2g_file *out, char *err, size_t cap);
uint32_t p2g_crc32(const void *data, size_t n);

/* Every item with a name (the game's English names, from ga_TextDic.nbl, as the game builds them):
 * fn gets its code (4 bytes, the first in the top byte), category (p2g_category), its name (UTF-8)
 * and whether it is a Visiphone password item. Returns how many, or -1 (`err` says why). */
typedef void (*p2g_item_fn)(void *ctx, uint32_t code, int category, const char *name, int visiphone);
int p2g_items(p2g_disc *d, p2g_item_fn fn, void *ctx, char *err, size_t cap);
const char *p2g_category(int category);   /* "Weapon", "Item", "Technique", ... ("" unknown) */
/* items.txt (the server's item names: docs/server-admin.md) from a disc image: how many, or -1. */
int p2g_write_items(const char *iso_path, const char *out_path, char *err, size_t cap);

/* The drop tables, one per file of su_ItemAreaDrop.pac (see gamedata.c for what picks which):
 * pointers into the unpacked file, valid during the call. */
typedef struct {
    int index;                    /* the file's number in the Pack (0-709) */
    int e_n, a_n, o_n;            /* enemy types, area list entries, object types (0: none) */
    const uint8_t *e_own;         /* e_n x 16: each enemy's own item (3 codes, 2 u16 thresholds) */
    const uint8_t *e_rows;        /* e_n x 42: type, type, kinds[3], rares[5], meseta min, max, 5 rare codes */
    const uint8_t *a_rows;        /* a_n x 24: code, 10 u16 thresholds */
    const uint8_t *o_rows;        /* o_n x 72: 4 x {3 codes, 3 u16 thresholds} */
} p2g_drop_table;
typedef void (*p2g_table_fn)(void *ctx, const p2g_drop_table *t);
int p2g_droptables(p2g_disc *d, p2g_table_fn fn, void *ctx, char *err, size_t cap);   /* how many, or -1 */
/* The enemies' English names by type (index 0 is none): how many written, or -1. */
int p2g_enemy_names(p2g_disc *d, char names[][32], int max, char *err, size_t cap);

/* The drop tables' area sets named from the game's missions: for each of the 34 sets (files
 * set x 20 to set x 20 + 19), the fields and missions whose first area uses it, most quests
 * first. Returns how many quests were placed, or -1. */
typedef struct {
    int set;                      /* 0-33 */
    int quests;                   /* quests with a field name that use it */
    char fields[136];             /* "Seabed Plant / Il Cabo Base" ("": none found) */
    char missions[600];           /* "Endrum Remnants, Seabed Echoes, ..." */
} p2g_area;
typedef void (*p2g_area_fn)(void *ctx, const p2g_area *a);
int p2g_area_names(p2g_disc *d, p2g_area_fn fn, void *ctx, char *err, size_t cap);

/* droptables_game.bin, enemies.txt and areas.txt in `dir` from a disc image (the server's drop
 * tables): how many tables, or -1. */
int p2g_write_droptables(const char *iso_path, const char *dir, char *err, size_t cap);

/* The disc ID in an image ("NPJH-50332": PSP2i): 0, or -1 when it has none. */
#define P2G_DISC_ID "NPJH-50332"
int p2g_disc_id(const char *iso_path, char *out, size_t cap);
/* The first PSP2i image (*.iso, by its disc ID) in a folder, as the game finds its own: 0, or -1. */
int p2g_find_disc(const char *dir, char *out, size_t cap);

/* The pieces used above, for the tests: the archive's cipher (a Blowfish whose round function
 * takes the bytes low first) and its decompressor (an LZ77 with flag bits). */
typedef struct { uint32_t p[18], s[4][256]; } p2g_cipher;
void p2g_cipher_init(p2g_cipher *c, const uint8_t *key, size_t keylen);   /* keylen 0: the bare tables */
void p2g_cipher_decrypt(const p2g_cipher *c, uint8_t *buf, size_t len);   /* whole 8-byte blocks */
void p2g_cipher_encrypt(const p2g_cipher *c, uint8_t *buf, size_t len);
/* Returns the bytes written (at most `cap`), or -1 when the input is broken. */
long p2g_lz_decode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
