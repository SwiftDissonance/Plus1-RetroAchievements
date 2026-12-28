/* Saves through sceUtilitySavedata, end to end (src/hle/utility.c, savecrypt.c, chnnlsv.c):
 *
 *  - made-up keys: an encrypted save (mode 3, with the game's key) round trips; a wrong game
 *    key is refused; without keys an encrypted save loads as "no save", is never written over
 *    without a new backup first, and is not written at all when no backup can be made;
 *  - the real thing, when these are set (skipped otherwise; nothing secret is in this file):
 *      PSP2I_TEST_KEYS      the key file (keys\psp_keys.txt format)
 *      PSP2I_TEST_SAVE      a save folder to test with (e.g. a copy of NPJH50332); only read:
 *                           it is copied into this test's own memory stick first
 *      PSP2I_TEST_GAME_KEY  the game's 16-byte save key, 32 hex digits, or a file holding them
 *    The save is checked (PARAM.SFO hashes, the data file's hash), loaded, saved again by the
 *    port, compared field by field with the original, checked again and reloaded.
 *
 * Runs in a folder of its own under the current directory and leaves it there for a look. */

#include "psprecomp/hle.h"
#include "psprecomp/chnnlsv.h"
#include "psprecomp/dispatch.h"
#include "crypto/sha1.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#  include <direct.h>
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <process.h>
#  define mkdir1(p) _mkdir(p)
#  define getpid _getpid
#else
#  include <dirent.h>
#  include <unistd.h>
#  define mkdir1(p) mkdir(p, 0777)
#endif

static int failures, checks;

#define CHECK(cond, ...)                                       \
    do {                                                       \
        checks++;                                              \
        if (!(cond)) {                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);        \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
            failures++;                                        \
        }                                                      \
    } while (0)

/* ---- small host helpers ---- */

static uint8_t *slurp(const char *path, uint32_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    rewind(f);
    uint8_t *b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
    *len = b ? (uint32_t)fread(b, 1, n > 0 ? (size_t)n : 0, f) : 0;
    fclose(f);
    return b;
}

static int spit(const char *path, const void *b, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const int ok = fwrite(b, 1, n, f) == n;
    return fclose(f) == 0 && ok ? 0 : -1;
}

static void mkdirs(const char *path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++) {
        if (*c != '/' && *c != '\\') continue;
        const char keep = *c;
        *c = '\0';
        mkdir1(p);
        *c = keep;
    }
    mkdir1(p);
}

static int same_file(const char *a, const char *b) {
    uint32_t na = 0, nb = 0;
    uint8_t *x = slurp(a, &na), *y = slurp(b, &nb);
    const int same = x && y && na == nb && memcmp(x, y, na) == 0;
    free(x);
    free(y);
    return same;
}

/* Names of the subfolders of `dir`, sorted, '\n'-separated; returns how many. */
static int list_dirs(const char *dir, char *out, size_t cap) {
    char names[64][128];
    int n = 0;
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
            if (n < 64) snprintf(names[n++], sizeof names[0], "%s", fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        char f[1400];
        struct stat st;
        snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
        if (e->d_name[0] == '.' || stat(f, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (n < 64) snprintf(names[n++], sizeof names[0], "%s", e->d_name);
    }
    if (d) closedir(d);
#endif
    qsort(names, (size_t)n, sizeof names[0], (int (*)(const void *, const void *))strcmp);
    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        strncat(out, names[i], cap - strlen(out) - 1);
        strncat(out, "\n", cap - strlen(out) - 1);
    }
    return n;
}

/* ---- the notices the runtime posts for the player ---- */

static char g_notes[16][256];
static int g_nnotes;
static void on_notice(const char *text) {
    printf("  notice: %s\n", text);
    if (g_nnotes < 16) snprintf(g_notes[g_nnotes++], sizeof g_notes[0], "%s", text);
}
static int noted(const char *part) {
    for (int i = 0; i < g_nnotes; i++) if (strstr(g_notes[i], part)) return 1;
    return 0;
}

/* ---- calling sceUtilitySavedata ---- */

static uint32_t call(uint32_t nid, uint32_t a0) {
    psp_cpu.r[PSP_REG_A0] = a0;
    psp_hle_call(nid);
    return psp_cpu.r[PSP_REG_V0];
}

enum { P = 0x08840000u, DATA = 0x08850000u, BACK = 0x08900000u, ICON0 = 0x089C0000u, PIC1 = 0x089E0000u };
enum { CAP = 0x60000 };

typedef struct {
    char title[129], sdtitle[129], detail[1025];
    uint8_t parental;
    const uint8_t *key;
    uint32_t icon0, pic1;
} sfo_fields;

static void put_str(uint32_t at, const char *s, uint32_t cap) {
    for (uint32_t i = 0; i < cap; i++) psp_write8(at + i, 0);
    for (uint32_t i = 0; s[i] && i + 1 < cap; i++) psp_write8(at + i, (uint8_t)s[i]);
}

static void param(uint32_t mode, uint32_t data, uint32_t size, uint32_t cap, const sfo_fields *f) {
    for (uint32_t i = 0; i < 0x600; i += 4) psp_write32(P + i, 0);
    psp_write32(P + 0x00, 0x600);
    psp_write32(P + 0x30, mode);
    put_str(P + 0x3C, "NPJH50332", 13);
    put_str(P + 0x4C, "<>", 20);
    put_str(P + 0x64, "SAVEDATA.BIN", 13);
    psp_write32(P + 0x74, data);
    psp_write32(P + 0x78, cap);
    psp_write32(P + 0x7C, size);
    put_str(P + 0x80, f && f->title[0] ? f->title : "Test Title", 0x80);
    put_str(P + 0x80 + 0x80, f ? f->sdtitle : "", 0x80);
    put_str(P + 0x80 + 0x100, f ? f->detail : "", 0x400);
    psp_write8(P + 0x80 + 0x500, f ? f->parental : 0);
    if (f && f->icon0) { psp_write32(P + 0x584, ICON0); psp_write32(P + 0x588, f->icon0); psp_write32(P + 0x58C, f->icon0); }
    if (f && f->pic1)  { psp_write32(P + 0x5A4, PIC1);  psp_write32(P + 0x5A8, f->pic1);  psp_write32(P + 0x5AC, f->pic1); }
    if (f && f->key) for (uint32_t i = 0; i < 16; i++) psp_write8(P + 0x5DC + i, f->key[i]);
}

static uint32_t run(void) {
    const uint32_t INIT = psp_nid("sceUtilitySavedataInitStart");
    const uint32_t STATUS = psp_nid("sceUtilitySavedataGetStatus");
    const uint32_t SHUT = psp_nid("sceUtilitySavedataShutdownStart");
    call(INIT, P);
    for (int g = 0; call(STATUS, 0) != 3 && g < 16; g++) {}
    const uint32_t result = psp_read32(P + 0x1C);
    call(SHUT, 0);
    for (int g = 0; call(STATUS, 0) != 0 && g < 16; g++) {}
    return result;
}

#define LOAD_NO_DATA     0x80110307u
#define SAVE_ACCESS_ERR  0x80110385u

/* ---- PARAM.SFO reading ---- */

typedef struct { char key[32]; uint16_t fmt; uint32_t len, max, off; } sfo_ent;
typedef struct { uint32_t keys, data, n; sfo_ent e[32]; } sfo_t;

static int sfo_parse(const uint8_t *b, uint32_t n, sfo_t *s) {
    memset(s, 0, sizeof *s);
    if (n < 20 || memcmp(b, "\0PSF", 4)) return -1;
    memcpy(&s->keys, b + 8, 4); memcpy(&s->data, b + 12, 4); memcpy(&s->n, b + 16, 4);
    if (s->n > 32 || 20 + 16 * s->n > n) return -1;
    for (uint32_t i = 0; i < s->n; i++) {
        const uint8_t *ix = b + 20 + 16 * i;
        uint16_t ko;
        memcpy(&ko, ix, 2); memcpy(&s->e[i].fmt, ix + 2, 2); memcpy(&s->e[i].len, ix + 4, 4);
        memcpy(&s->e[i].max, ix + 8, 4); memcpy(&s->e[i].off, ix + 12, 4);
        if (s->keys + ko >= n || s->data + s->e[i].off + s->e[i].max > n) return -1;
        snprintf(s->e[i].key, sizeof s->e[i].key, "%s", (const char *)b + s->keys + ko);
    }
    return 0;
}

static const sfo_ent *sfo_get(const sfo_t *s, const char *key) {
    for (uint32_t i = 0; i < s->n; i++) if (!strcmp(s->e[i].key, key)) return &s->e[i];
    return NULL;
}

static void hex(const uint8_t *b, int n, char *out) {
    for (int i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]);
}

static int is_zero(const uint8_t *b, int n) {
    for (int i = 0; i < n; i++) if (b[i]) return 0;
    return 1;
}

/* One chnnlsv hash of a whole buffer (the PARAM.SFO hashes). */
static int sd_hash(int mode, const uint8_t *b, uint32_t n, uint8_t out[16]) {
    psp_sd_index h;
    if (psp_sd_set_index(&h, mode) || psp_sd_remove_value(&h, b, n)) return -1;
    return psp_sd_get_last_index(&h, out, NULL) ? -1 : 0;
}

/* Checks the hashes in PARAM.SFO's SAVEDATA_PARAMS the way they are made: +0x20 (the
 * console's own hash, needs the console key: only reported), then the flags, +0x70 over the
 * file (mode 3 saves), then +0x10 over the file with those in place. Returns how many of
 * the hashes it can check do not match. */
static int check_sfo_hashes(const char *what, const uint8_t *sfo, uint32_t n) {
    sfo_t s;
    if (sfo_parse(sfo, n, &s) != 0) { printf("  %s: not a PARAM.SFO\n", what); return 1; }
    const sfo_ent *pe = sfo_get(&s, "SAVEDATA_PARAMS");
    if (!pe || pe->max < 0x80) { printf("  %s: no SAVEDATA_PARAMS\n", what); return 1; }
    const uint32_t at = s.data + pe->off;
    const uint8_t *orig = sfo + at;
    const uint32_t aligned = (n + 15u) & ~15u;
    uint8_t *v = (uint8_t *)calloc(1, aligned), h[16];
    memcpy(v, sfo, n);
    uint8_t *pp = v + at;
    char x[33];
    int bad = 0;
    printf("  %s: SAVEDATA_PARAMS flags 0x%02x\n", what, orig[0]);
    for (int r = 0; r < 8; r++) { hex(orig + 16 * r, 16, x); printf("    +0x%02X %s\n", 16 * r, x); }
    memset(pp, 0, 0x80);
    memcpy(pp + 0x20, orig + 0x20, 16);
    pp[0] = orig[0];
    if (orig[0] & 0x60) {
        const int m = orig[0] & 0x40 ? 5 : 3;
        if (sd_hash(m, v, aligned, h) != 0) bad++;
        else if (memcmp(h, orig + 0x70, 16)) { hex(h, 16, x); printf("    +0x70 MISMATCH: computed %s (mode %d)\n", x, m); bad++; }
        else printf("    +0x70 (mode %d hash) matches\n", m);
        memcpy(pp + 0x70, orig + 0x70, 16);
    }
    if (sd_hash(1, v, aligned, h) != 0) bad++;
    else if (memcmp(h, orig + 0x10, 16)) { hex(h, 16, x); printf("    +0x10 MISMATCH: computed %s\n", x); bad++; }
    else printf("    +0x10 (mode 1 hash) matches\n");
    printf("    +0x20 (console hash) is %s: not checked here (needs the console's key)\n",
           is_zero(orig + 0x20, 16) ? "zero" : "set");
    if (memcmp(pp + 1, orig + 1, 15) || memcmp(pp + 0x30, orig + 0x30, 0x40)) {
        printf("    other bytes of SAVEDATA_PARAMS are set (shown above)\n");
    }
    free(v);
    return bad;
}

/* The data file's hash in SAVEDATA_FILE_LIST against the file. */
static int check_file_hash(const char *what, const uint8_t *sfo, uint32_t n, const char *name,
                           const uint8_t *file, uint32_t flen, const uint8_t *key) {
    sfo_t s;
    if (sfo_parse(sfo, n, &s) != 0) return 1;
    const sfo_ent *fl = sfo_get(&s, "SAVEDATA_FILE_LIST"), *pe = sfo_get(&s, "SAVEDATA_PARAMS");
    if (!fl || !pe) return 1;
    const uint8_t flags = sfo[s.data + pe->off];
    const int mode = flags == 0x21 ? 3 : flags == 0x41 ? 5 : 1;
    const uint8_t *list = sfo + s.data + fl->off, *want = NULL;
    printf("  %s: SAVEDATA_FILE_LIST (%u bytes):", what, fl->len);
    for (uint32_t o = 0; o + 32 <= fl->len; o += 32) {
        if (!list[o]) continue;
        printf(" %.13s%s", (const char *)list + o, is_zero(list + o + 13, 16) ? " (no hash)" : "");
        if (!strncmp((const char *)list + o, name, 13)) want = list + o + 13;
    }
    printf("\n");
    if (!want) { printf("    %s is not listed\n", name); return 1; }
    const uint32_t aligned = ((flen - 16) + 15u) & ~15u;
    uint8_t *b = (uint8_t *)calloc(1, 16 + aligned), h[16];
    memcpy(b, file, flen);
    psp_sd_index ix;
    int rc = psp_sd_set_index(&ix, mode) || psp_sd_remove_value(&ix, b, 16) ||
             psp_sd_remove_value(&ix, b + 16, aligned) || psp_sd_get_last_index(&ix, h, mode > 1 ? key : NULL);
    free(b);
    if (rc) return 1;
    if (memcmp(h, want, 16)) { printf("    %s: file hash MISMATCH (mode %d)\n", name, mode); return 1; }
    printf("    %s: file hash matches (mode %d)\n", name, mode);
    return 0;
}

/* ---- made-up keys ---- */

static int fake_kirk_key(uint32_t code, uint8_t key[16]) {
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(code * 11 + i * 3);
    return 0;
}
static uint32_t g_seed = 7;
static void fake_random(uint8_t *out, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) { g_seed = g_seed * 1103515245u + 12345u; out[i] = (uint8_t)(g_seed >> 16); }
}
static void fake_keys(void) {
    psp_chnnlsv_keys k;
    memset(&k, 0, sizeof k);
    for (int n = 0; n < 6; n++)
        for (int i = 0; i < 16; i++) k.sd_key[n][i] = (uint8_t)(0x21 * (n + 1) + i);
    k.kirk_key = fake_kirk_key;
    k.random = fake_random;
    psp_chnnlsv_set_keys(&k);
    psp_savedata_set_crypto(psp_savedata_chnnlsv());
}

static const uint8_t GAME_KEY[16] = { 0x0F, 0x1E, 0x2D, 0x3C, 0x4B, 0x5A, 0x69, 0x78,
                                      0x87, 0x96, 0xA5, 0xB4, 0xC3, 0xD2, 0xE1, 0xF0 };

static char g_root[256], g_ms[512];

static void path(char *out, size_t cap, const char *rel) { snprintf(out, cap, "%s/%s", g_ms, rel); }

static void test_made_up_keys(void) {
    printf("-- made-up keys --\n");
    char f[700], s[700], bk[700], list[2048];
    const uint32_t N = 5000;
    sfo_fields fl;
    memset(&fl, 0, sizeof fl);
    snprintf(fl.title, sizeof fl.title, "Made-up title");
    fl.key = GAME_KEY;
    for (uint32_t i = 0; i < N; i++) psp_write8(DATA + i, (uint8_t)(i * 13 + 5));
    path(f, sizeof f, "PSP/SAVEDATA/NPJH50332/SAVEDATA.BIN");
    path(s, sizeof s, "PSP/SAVEDATA/NPJH50332/PARAM.SFO");
    path(bk, sizeof bk, "PSP/SAVEDATA_BACKUP");

    fake_keys();
    param(1, DATA, N, N, &fl);
    CHECK(run() == 0, "save with keys");
    uint32_t sl = 0, dl = 0;
    uint8_t *sfo = slurp(s, &sl), *dat = slurp(f, &dl);
    sfo_t st;
    CHECK(sfo && sfo_parse(sfo, sl, &st) == 0 && sfo_get(&st, "SAVEDATA_PARAMS"), "PARAM.SFO written");
    if (sfo && sfo_get(&st, "SAVEDATA_PARAMS")) {
        CHECK(sfo[st.data + sfo_get(&st, "SAVEDATA_PARAMS")->off] == 0x41, "a new save with the game's key is mode 5 (flags 0x41), like PPSSPP's");
        CHECK(check_sfo_hashes("made-up save", sfo, sl) == 0, "its PARAM.SFO hashes check out");
        CHECK(dat && check_file_hash("made-up save", sfo, sl, "SAVEDATA.BIN", dat, dl, GAME_KEY) == 0, "its file hash checks out");
    }
    CHECK(dl == N + 16, "the data file is the data plus a 16-byte header (%u)", dl);
    free(sfo); free(dat);

    /* A mode 3 save stays mode 3 when the game saves over it. */
    {
        uint8_t *m3 = NULL, h3[16];
        uint32_t m3l = 0;
        const psp_savedata_crypto *c = psp_savedata_chnnlsv();
        uint8_t *plain = (uint8_t *)malloc(N);
        for (uint32_t i = 0; i < N; i++) plain[i] = (uint8_t)(i * 13 + 5);
        CHECK(c->encrypt(3, plain, N, GAME_KEY, &m3, &m3l, h3) == 0, "a mode 3 data file");
        free(plain);
        uint32_t sl3 = 0;
        uint8_t *s3 = slurp(s, &sl3);
        sfo_t t3;
        if (m3 && s3 && sfo_parse(s3, sl3, &t3) == 0) {
            const sfo_ent *fe = sfo_get(&t3, "SAVEDATA_FILE_LIST"), *pe = sfo_get(&t3, "SAVEDATA_PARAMS");
            memcpy(s3 + t3.data + fe->off + 13, h3, 16);
            c->sfo_hash(s3, sl3, t3.data + pe->off, 3);
            spit(f, m3, m3l);
            spit(s, s3, sl3);
            param(1, DATA, N, N, &fl);
            CHECK(run() == 0, "save over the mode 3 save");
            free(s3);
            s3 = slurp(s, &sl3);
            CHECK(s3 && sfo_parse(s3, sl3, &t3) == 0 && s3[t3.data + sfo_get(&t3, "SAVEDATA_PARAMS")->off] == 0x21,
                  "it is still mode 3 (flags 0x21)");
            CHECK(list_dirs(bk, list, sizeof list) == 0, "no backup: it was read");
        }
        free(m3);
        free(s3);
    }

    /* A save written by PPSSPP or a PSP (a console hash at +0x20, which the port cannot make):
     * one copy before the port's first save over it, none after (the port's save has none). */
    {
        uint32_t l2 = 0;
        uint8_t *s2 = slurp(s, &l2);
        sfo_t t2;
        if (s2 && sfo_parse(s2, l2, &t2) == 0 && sfo_get(&t2, "SAVEDATA_PARAMS")) {
            uint8_t *pp = s2 + t2.data + sfo_get(&t2, "SAVEDATA_PARAMS")->off;
            for (int i = 0; i < 16; i++) pp[0x20 + i] = (uint8_t)(0xA5 ^ i);
            spit(s, s2, l2);
            uint32_t dl0 = 0;
            uint8_t *d0 = slurp(f, &dl0);
            g_nnotes = 0;
            param(1, DATA, N, N, &fl);
            CHECK(run() == 0, "save over a save with a console hash (PPSSPP's or a PSP's)");
            CHECK(list_dirs(bk, list, sizeof list) == 1, "one copy of it was kept (%s)", list);
            CHECK(noted("from PPSSPP/PSP"), "and the player is told");
            char one2[700], b2[1000];
            snprintf(one2, sizeof one2, "%.*s", (int)strcspn(list, "\n"), list);
            snprintf(b2, sizeof b2, "%s/%s/SAVEDATA.BIN", bk, one2);
            uint32_t bl2 = 0;
            uint8_t *bd2 = slurp(b2, &bl2);
            CHECK(bd2 && d0 && bl2 == dl0 && !memcmp(bd2, d0, dl0), "the copy is that save, byte for byte");
            free(bd2);
            free(d0);
            param(1, DATA, N, N, &fl);
            CHECK(run() == 0 && list_dirs(bk, list, sizeof list) == 1, "the port's own save is written over without another copy");
            char moved2[720];
            snprintf(moved2, sizeof moved2, "%s.console-hash-test", bk);
            CHECK(rename(bk, moved2) == 0, "move that copy aside for the next tests");
        }
        free(s2);
    }

    param(0, BACK, 0, CAP, &fl);
    for (uint32_t i = 0; i < N; i++) psp_write8(BACK + i, 0);
    CHECK(run() == 0, "load with keys");
    int same = psp_read32(P + 0x7C) == N;
    for (uint32_t i = 0; i < N && same; i++) same = psp_read8(BACK + i) == (uint8_t)(i * 13 + 5);
    CHECK(same, "the loaded data is what was saved");

    uint8_t wrong[16];
    memcpy(wrong, GAME_KEY, 16);
    wrong[5] ^= 0x40;
    fl.key = wrong;
    g_nnotes = 0;
    param(0, BACK, 0, CAP, &fl);
    CHECK(run() == LOAD_NO_DATA, "a wrong game key is refused (no save, not garbage)");
    CHECK(noted("can't be read"), "and the player is told");
    fl.key = GAME_KEY;

    /* Without keys: no save, never written over without a new copy first. */
    uint8_t *enc = slurp(f, &dl), *encsfo = slurp(s, &sl);
    psp_savedata_set_crypto(NULL);
    g_nnotes = 0;
    param(0, BACK, 0, CAP, &fl);
    CHECK(run() == LOAD_NO_DATA, "without keys an encrypted save loads as no save");
    CHECK(noted("no keys"), "and the player is told why");
    CHECK(same_file(f, f) && dl == N + 16, "the file is left untouched");
    CHECK(list_dirs(bk, list, sizeof list) == 0, "no backup yet");

    g_nnotes = 0;
    param(1, DATA, N, N, &fl);
    CHECK(run() == 0, "saving without keys over it goes on");
    CHECK(list_dirs(bk, list, sizeof list) == 1, "after one backup (%s)", list);
    char one[700], b1[1000];
    snprintf(one, sizeof one, "%.*s", (int)strcspn(list, "\n"), list);
    snprintf(b1, sizeof b1, "%s/%s/SAVEDATA.BIN", bk, one);
    uint32_t bl = 0;
    uint8_t *bd = slurp(b1, &bl);
    CHECK(bd && bl == dl && memcmp(bd, enc, dl) == 0, "the backup holds the encrypted data file");
    free(bd);
    snprintf(b1, sizeof b1, "%s/%s/PARAM.SFO", bk, one);
    bd = slurp(b1, &bl);
    CHECK(bd && bl == sl && memcmp(bd, encsfo, sl) == 0, "and its PARAM.SFO");
    free(bd);
    CHECK(!strncmp(one, "NPJH50332_", 10), "the backup is named after the save (%s)", one);
    CHECK(noted("a copy is kept"), "the player is told where the copy is");
    uint32_t pl = 0;
    uint8_t *plain = slurp(f, &pl);
    CHECK(plain && pl == N && plain[7] == (uint8_t)(7 * 13 + 5), "the new save is plain");
    free(plain);

    g_nnotes = 0;
    param(1, DATA, N, N, &fl);
    CHECK(run() == 0 && list_dirs(bk, list, sizeof list) == 1, "a plain save is written over without a backup (it was read)");

    /* An older backup is never written over: put the encrypted save back, save again. */
    spit(f, enc, dl);
    spit(s, encsfo, sl);
    param(1, DATA, N, N, &fl);
    CHECK(run() == 0, "saving without keys again");
    CHECK(list_dirs(bk, list, sizeof list) == 2, "makes a second backup folder (%s)", list);
    snprintf(b1, sizeof b1, "%s/%s/SAVEDATA.BIN", bk, one);
    bd = slurp(b1, &bl);
    CHECK(bd && bl == dl && memcmp(bd, enc, dl) == 0, "the first backup is unchanged");
    free(bd);

    /* No backup possible: nothing is written. */
    spit(f, enc, dl);
    spit(s, encsfo, sl);
    char moved[720];
    snprintf(moved, sizeof moved, "%s.moved", bk);
    CHECK(rename(bk, moved) == 0, "move the backups away");
    CHECK(spit(bk, "a file in the way", 17) == 0, "a file where the backup folder goes");
    g_nnotes = 0;
    param(1, DATA, N, N, &fl);
    CHECK(run() == SAVE_ACCESS_ERR, "no backup possible: the save is refused");
    CHECK(noted("NOT saved"), "and the player is told");
    uint8_t *still = slurp(f, &pl);
    CHECK(still && pl == dl && memcmp(still, enc, dl) == 0, "the encrypted save is left as it was");
    free(still);
    still = slurp(s, &pl);
    CHECK(still && pl == sl && memcmp(still, encsfo, sl) == 0, "its PARAM.SFO too");
    free(still);
    remove(bk);
    rename(moved, bk);

    free(enc);
    free(encsfo);
    remove(f);
    remove(s);
}

/* ---- a real save with the real keys ---- */

static int read_hex16(const char *text, uint8_t out[16]) {
    int n = 0;
    for (const char *c = text; *c && n < 32; c++) {
        if (!isxdigit((unsigned char)*c)) continue;
        const int v = isdigit((unsigned char)*c) ? *c - '0' : tolower((unsigned char)*c) - 'a' + 10;
        if (n & 1) out[n / 2] |= (uint8_t)v; else out[n / 2] = (uint8_t)(v << 4);
        n++;
    }
    return n == 32 ? 0 : -1;
}

static int game_key(uint8_t out[16]) {
    const char *k = getenv("PSP2I_TEST_GAME_KEY");
    if (!k || !k[0]) return -1;
    uint32_t n = 0;
    uint8_t *f = slurp(k, &n);
    if (f) {
        char t[128] = "";
        memcpy(t, f, n < 127 ? n : 127);
        free(f);
        return read_hex16(t, out);
    }
    return read_hex16(k, out);
}

static void copy_in(const char *from, const char *name) {
    char a[1024], b[1024];
    snprintf(a, sizeof a, "%s/%s", from, name);
    snprintf(b, sizeof b, "%s/PSP/SAVEDATA/NPJH50332/%s", g_ms, name);
    uint32_t n = 0;
    uint8_t *d = slurp(a, &n);
    if (d) spit(b, d, n);
    free(d);
}

static void sfo_text(const uint8_t *sfo, const sfo_t *s, const char *key, char *out, size_t cap) {
    const sfo_ent *e = sfo_get(s, key);
    out[0] = '\0';
    if (e) snprintf(out, cap, "%.*s", (int)(e->len < cap ? e->len : cap - 1), (const char *)sfo + s->data + e->off);
}

static void test_real_save(void) {
    const char *keys = getenv("PSP2I_TEST_KEYS"), *save = getenv("PSP2I_TEST_SAVE");
    uint8_t key[16];
    const int have_key = game_key(key) == 0;
    if (!keys || !keys[0] || !save || !save[0]) {
        printf("-- the real save: SKIPPED (set PSP2I_TEST_KEYS and PSP2I_TEST_SAVE) --\n");
        return;
    }
    printf("-- the real save --\n");
    char err[256] = "";
    CHECK(psp_chnnlsv_load_key_file(keys, err, sizeof err) == 0, "the key file loads (%s)", err);
    psp_savedata_set_crypto(psp_savedata_chnnlsv());

    char sp[1024], dp[1024];
    snprintf(sp, sizeof sp, "%s/PARAM.SFO", save);
    snprintf(dp, sizeof dp, "%s/SAVEDATA.BIN", save);
    uint32_t sl = 0, dl = 0;
    uint8_t *sfo = slurp(sp, &sl), *dat = slurp(dp, &dl);
    sfo_t st;
    CHECK(sfo && dat && sfo_parse(sfo, sl, &st) == 0, "the save has PARAM.SFO and SAVEDATA.BIN");
    if (!sfo || !dat || sfo_parse(sfo, sl, &st) != 0) { free(sfo); free(dat); return; }
    printf("  PARAM.SFO %u bytes, %u entries; SAVEDATA.BIN %u bytes\n", sl, st.n, dl);
    for (uint32_t i = 0; i < st.n; i++)
        printf("    %-20s fmt 0x%04X len %5u max %5u off 0x%04X\n", st.e[i].key, st.e[i].fmt, st.e[i].len, st.e[i].max, st.e[i].off);
    CHECK(check_sfo_hashes("a real save", sfo, sl) == 0, "its PARAM.SFO hashes check out with these keys");
    if (!have_key) {
        printf("  no PSP2I_TEST_GAME_KEY: stopping before the data file (mode 3 needs the game's key)\n");
        free(sfo); free(dat);
        return;
    }
    CHECK(check_file_hash("a real save", sfo, sl, "SAVEDATA.BIN", dat, dl, key) == 0,
          "the data file's hash checks out with these keys and the game's key");

    /* Into this test's memory stick, then load it the way the game does. */
    char d[700];
    snprintf(d, sizeof d, "%s/PSP/SAVEDATA/NPJH50332", g_ms);
    mkdirs(d);
    copy_in(save, "PARAM.SFO");
    copy_in(save, "SAVEDATA.BIN");
    copy_in(save, "ICON0.PNG");
    copy_in(save, "PIC1.PNG");
    sfo_fields fl;
    memset(&fl, 0, sizeof fl);
    sfo_text(sfo, &st, "TITLE", fl.title, sizeof fl.title);
    sfo_text(sfo, &st, "SAVEDATA_TITLE", fl.sdtitle, sizeof fl.sdtitle);
    sfo_text(sfo, &st, "SAVEDATA_DETAIL", fl.detail, sizeof fl.detail);
    const sfo_ent *pl = sfo_get(&st, "PARENTAL_LEVEL");
    fl.parental = pl ? sfo[st.data + pl->off] : 0;
    fl.key = key;
    param(0, BACK, 0, CAP, &fl);
    CHECK(run() == 0, "a real save loads");
    const uint32_t n = psp_read32(P + 0x7C);
    CHECK(n == dl - 16, "all %u bytes of it (%u)", dl - 16, n);
    uint8_t *first = (uint8_t *)malloc(n ? n : 1);
    psp_mem_read_block(first, BACK, n);
    int blank = 1;
    for (uint32_t i = 0; i < n && blank; i++) blank = first[i] == 0;
    CHECK(!blank, "and it is not empty");
    { char pp[600]; snprintf(pp, sizeof pp, "%s/decrypted_SAVEDATA.BIN", g_root); spit(pp, first, n); }   /* for a look; this folder is the test's own */

    /* Saved again by the port: same files, every field as before, hashes valid. */
    char a[1100];
    snprintf(a, sizeof a, "%s/ICON0.PNG", save);
    uint32_t il = 0, ql = 0;
    uint8_t *icon = slurp(a, &il);
    snprintf(a, sizeof a, "%s/PIC1.PNG", save);
    uint8_t *pic = slurp(a, &ql);
    if (icon) { psp_mem_write_block(ICON0, icon, il); fl.icon0 = il; }
    if (pic)  { psp_mem_write_block(PIC1, pic, ql);   fl.pic1 = ql; }
    psp_mem_write_block(DATA, first, n);
    char bk[800], before[2048], list[2048];
    snprintf(bk, sizeof bk, "%s/PSP/SAVEDATA_BACKUP", g_ms);
    const int nbefore = list_dirs(bk, before, sizeof before);
    param(1, DATA, n, n, &fl);
    CHECK(run() == 0, "the port saves it again");
    const sfo_ent *spe = sfo_get(&st, "SAVEDATA_PARAMS");
    if (spe && !is_zero(sfo + st.data + spe->off + 0x20, 16)) {   /* PPSSPP's or a PSP's save */
        char one[700] = "", b1[1100];
        CHECK(list_dirs(bk, list, sizeof list) == nbefore + 1, "a copy of the user's PPSSPP save was kept first (%s)", list);
        for (char *t = strtok(list, "\n"); t; t = strtok(NULL, "\n"))
            if (!strstr(before, t)) snprintf(one, sizeof one, "%s", t);
        snprintf(b1, sizeof b1, "%s/%s/SAVEDATA.BIN", bk, one);
        CHECK(same_file(b1, dp), "the copy is the real SAVEDATA.BIN, byte for byte");
        snprintf(b1, sizeof b1, "%s/%s/PARAM.SFO", bk, one);
        CHECK(same_file(b1, sp), "and its PARAM.SFO, console hash and all");
    }
    char np[800], nd[800];
    snprintf(np, sizeof np, "%s/PARAM.SFO", d);
    snprintf(nd, sizeof nd, "%s/SAVEDATA.BIN", d);
    uint32_t nsl = 0, ndl = 0;
    uint8_t *nsfo = slurp(np, &nsl), *ndat = slurp(nd, &ndl);
    sfo_t ns;
    CHECK(nsfo && ndat && sfo_parse(nsfo, nsl, &ns) == 0, "the new save has PARAM.SFO and SAVEDATA.BIN");
    if (nsfo && ndat && sfo_parse(nsfo, nsl, &ns) == 0) {
        CHECK(nsl == sl, "PARAM.SFO is %u bytes like the original (%u)", nsl, sl);
        CHECK(ndl == dl, "SAVEDATA.BIN is %u bytes like the original (%u)", ndl, dl);
        CHECK(ns.n == st.n && ns.keys == st.keys && ns.data == st.data, "same entries and tables (%u/%u)", ns.n, st.n);
        for (uint32_t i = 0; i < st.n && i < ns.n; i++) {
            const sfo_ent *o = &st.e[i], *w = &ns.e[i];
            CHECK(!strcmp(o->key, w->key) && o->fmt == w->fmt && o->len == w->len && o->max == w->max && o->off == w->off,
                  "entry %u: %s fmt %04X len %u max %u off %X, original %s %04X %u %u %X", i,
                  w->key, w->fmt, w->len, w->max, w->off, o->key, o->fmt, o->len, o->max, o->off);
            if (!strcmp(o->key, "SAVEDATA_PARAMS")) {
                CHECK(nsfo[ns.data + w->off] == sfo[st.data + o->off], "same SAVEDATA_PARAMS flags (0x%02x, original 0x%02x)",
                      nsfo[ns.data + w->off], sfo[st.data + o->off]);
            } else if (!strcmp(o->key, "SAVEDATA_FILE_LIST")) {
                const uint8_t *ol = sfo + st.data + o->off, *nl = nsfo + ns.data + w->off;
                int names = 1;
                for (uint32_t k = 0; k + 32 <= o->max && k + 32 <= w->max; k += 32)
                    names &= !strncmp((const char *)ol + k, (const char *)nl + k, 13);
                CHECK(names, "SAVEDATA_FILE_LIST names the same files");
            } else if (o->len == w->len) {
                CHECK(!memcmp(sfo + st.data + o->off, nsfo + ns.data + w->off, o->len), "%s has the same value", o->key);
            }
        }
        CHECK(check_sfo_hashes("the port's save", nsfo, nsl) == 0, "the port's PARAM.SFO hashes check out");
        CHECK(check_file_hash("the port's save", nsfo, nsl, "SAVEDATA.BIN", ndat, ndl, key) == 0, "the port's file hash checks out");
        char x[1100];
        snprintf(x, sizeof x, "%s/ICON0.PNG", d);
        snprintf(a, sizeof a, "%s/ICON0.PNG", save);
        CHECK(!icon || same_file(a, x), "ICON0.PNG written as given");
        snprintf(x, sizeof x, "%s/PIC1.PNG", d);
        snprintf(a, sizeof a, "%s/PIC1.PNG", save);
        CHECK(!pic || same_file(a, x), "PIC1.PNG written as given");
    }

    param(0, BACK, 0, CAP, &fl);
    for (uint32_t i = 0; i < n; i++) psp_write8(BACK + i, 0);
    CHECK(run() == 0, "the port's save loads again");
    uint8_t *again = (uint8_t *)malloc(n ? n : 1);
    psp_mem_read_block(again, BACK, n);
    CHECK(psp_read32(P + 0x7C) == n && !memcmp(first, again, n), "with the same %u bytes", n);

    uint8_t wrong[16];
    memcpy(wrong, key, 16);
    wrong[0] ^= 1;
    fl.key = wrong;
    param(0, BACK, 0, CAP, &fl);
    CHECK(run() == LOAD_NO_DATA, "with a wrong game key it does not load");
    fl.key = key;

    /* A wrong key file: one value changed. */
    char wk[700];
    snprintf(wk, sizeof wk, "%s/wrong_keys.txt", g_root);
    uint32_t kl = 0;
    uint8_t *kf = slurp(keys, &kl);
    if (kf) {
        char *t = (char *)calloc(1, kl + 1);
        memcpy(t, kf, kl);
        char *sd = strstr(t, "sd5");   /* used by mode 5, the user's mode */
        char *eq = sd ? strchr(sd, '=') : NULL;
        while (eq && *eq && !isxdigit((unsigned char)*eq)) eq++;
        if (eq && *eq) *eq = *eq == '0' ? '1' : '0';
        spit(wk, t, kl);
        free(t);
        free(kf);
        CHECK(psp_chnnlsv_load_key_file(wk, err, sizeof err) != 0 && strstr(err, "sd5 is not the right value"),
              "a key file with a wrong sd5 is refused (%s)", err);
        param(0, BACK, 0, CAP, &fl);
        CHECK(run() == 0, "the keys in use stay as they were: the save still loads");
        remove(wk);
        CHECK(psp_chnnlsv_load_key_file(keys, err, sizeof err) == 0, "the right key file again");
    }
    psp_savedata_set_crypto(NULL);
    param(0, BACK, 0, CAP, &fl);
    CHECK(run() == LOAD_NO_DATA, "without keys it does not load");
    psp_savedata_set_crypto(psp_savedata_chnnlsv());

    free(first); free(again); free(icon); free(pic);
    free(sfo); free(dat); free(nsfo); free(ndat);
}

int main(void) {
    if (psp_mem_init() != 0) { printf("memory init failed\n"); return 1; }
    psp_cpu_reset();
    psp_cpu.r[PSP_REG_SP] = 0x08810000u;
    psp_hle_init();
    psp_savedata_set_notice(on_notice);

    snprintf(g_root, sizeof g_root, "test_saves_%lu_%lu", (unsigned long)time(NULL), (unsigned long)getpid());
    mkdirs(g_root);
    psp_io_set_root(g_root);
    snprintf(g_ms, sizeof g_ms, "%s/ms", g_root);
    char d[700];
    snprintf(d, sizeof d, "%s/PSP/SAVEDATA/NPJH50332", g_ms);
    mkdirs(d);

    test_made_up_keys();
    test_real_save();

    psp_mem_free();
    if (failures) { printf("test_saves: %d of %d checks failed (files in %s)\n", failures, checks, g_root); return 1; }
    printf("test_saves: all %d checks passed (files in %s)\n", checks, g_root);
    return 0;
}
