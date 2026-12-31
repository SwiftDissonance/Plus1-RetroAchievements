/* psp2i_pack: makes InfinityPlus1_Setup.exe from the setup program and the built game (payload.h).
 *
 *   psp2i_pack --stub psp2i_setup.exe --out InfinityPlus1_Setup.exe --eboot EBOOT.BIN
 *              --dir prod ""
 *              [--file installer\keys_README.txt keys/README.txt]
 *
 * --dir SRC DEST   every file under SRC, at DEST/... in the install folder (DEST "" = its root).
 *                  Left out: what a game folder gathers by being played or set up (GameData,
 *                  logs, saves, english_voices, *.iso, EBOOT.BIN, *.ini, dumps, *.pdb, the old README.txt).
 * --file SRC DEST  one file, if it exists (optional extras such as the console server).
 * --eboot FILE     the decrypted EBOOT the game was recompiled from: the setup program checks
 *                  the user's disc against its code region's hash.
 * --code-hash-file FILE  that hash instead, 16 hex digits at the file's start (installer/code_hash.txt): no EBOOT needed.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "payload.h"
#include "discs.h"

#define CODE_LO 0x08804040u
#define CODE_HI 0x08DFC170u

typedef struct { char src[1024]; char dst[208]; } item;
static item *g_items;
static int g_n, g_cap;

static void add_item(const char *src, const char *dst) {
    if (g_n == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 64;
        g_items = (item *)realloc(g_items, (size_t)g_cap * sizeof *g_items);
        if (!g_items) { fprintf(stderr, "out of memory\n"); exit(1); }
    }
    snprintf(g_items[g_n].src, sizeof g_items[g_n].src, "%s", src);
    snprintf(g_items[g_n].dst, sizeof g_items[g_n].dst, "%s", dst);
    g_n++;
}

static int ends_with(const char *s, const char *suffix) {
    const size_t a = strlen(s), b = strlen(suffix);
    return a >= b && _stricmp(s + a - b, suffix) == 0;
}

/* What a played or set-up game folder has that the setup program must not carry. */
static int left_out(const char *name, int is_dir) {
    static const char *const dirs[] = { "GameData", "logs", "english_voices", "dumps", "fonts", "font", "Data", "TEXTURES", "memstick", "server", "ra_badges" };
    if (is_dir) {
        for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) if (!_stricmp(name, dirs[i])) return 1;
        return !_strnicmp(name, "NPJH50332", 9);
    }
    return ends_with(name, ".iso") || !_stricmp(name, "EBOOT.BIN") || ends_with(name, ".ini") || ends_with(name, ".pdb") ||
           ends_with(name, ".part") || !_strnicmp(name, "crash_", 6) || !_stricmp(name, "character_backup.txt") ||
           ends_with(name, ".tmp") ||
           !_stricmp(name, "README.txt") ||      /* an old read-me; the ones we ship (keys/, licenses/) come in with --file */
           !_stricmp(name, "psp_keys.txt") ||     /* the player's own keys: never packed */
           !_stricmp(name, "retroachievements.json") ||   /* the player's own sign-in, as good as a password: never packed */
           !_stricmp(name, "infinityplus1-server.exe") ||   /* packed only as server/infinityplus1-server.exe */
           !_stricmp(name, "psp2i.exe") || !_stricmp(name, "PSP2i Server.exe") ||  /* names from before the rename */
           !_stricmp(name, "InfinityPlus1.exe");  /* made from the game: built on the player's PC */
}

static void add_dir(const char *src, const char *dst) {
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", src);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { fprintf(stderr, "psp2i_pack: %s: no such folder\n", src); exit(1); }
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        const int is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (left_out(fd.cFileName, is_dir)) continue;
        char s[1100], d[400];
        snprintf(s, sizeof s, "%s\\%s", src, fd.cFileName);
        snprintf(d, sizeof d, "%s%s%s", dst, dst[0] ? "/" : "", fd.cFileName);
        if (is_dir) add_dir(s, d);
        else add_item(s, d);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static uint8_t *read_all(const char *path, uint64_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    _fseeki64(f, 0, SEEK_END);
    const int64_t n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    uint8_t *b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
    if (b && n > 0 && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = (uint64_t)n;
    return b;
}

int main(int argc, char **argv) {
    const char *stub = NULL, *out = NULL, *eboot = NULL, *hash_file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--stub") && i + 1 < argc) stub = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--eboot") && i + 1 < argc) eboot = argv[++i];
        else if (!strcmp(argv[i], "--code-hash-file") && i + 1 < argc) hash_file = argv[++i];
        else if (!strcmp(argv[i], "--dir") && i + 2 < argc) { add_dir(argv[i + 1], argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--file") && i + 2 < argc) {
            if (GetFileAttributesA(argv[i + 1]) != INVALID_FILE_ATTRIBUTES) add_item(argv[i + 1], argv[i + 2]);
            else printf("psp2i_pack: %s is not there; left out\n", argv[i + 1]);
            i += 2;
        } else {
            fprintf(stderr, "usage: psp2i_pack --stub SETUP.EXE --out OUT.EXE {--eboot EBOOT.BIN | --code-hash-file FILE} --dir SRC DEST ... [--file SRC DEST ...]\n");
            return 2;
        }
    }
    if (!stub || !out || !eboot == !hash_file || !g_n) { fprintf(stderr, "psp2i_pack: --stub, --out, one of --eboot and --code-hash-file, and at least one --dir are needed\n"); return 2; }

    payload_header hdr;
    memset(&hdr, 0, sizeof hdr);
    memcpy(hdr.magic, PAYLOAD_MAGIC, 8);
    hdr.version = PAYLOAD_VERSION;
    hdr.count = (uint32_t)g_n;
    hdr.code_lo = CODE_LO;
    hdr.code_hi = CODE_HI;
    if (hash_file) {
        uint64_t n;
        char hex[17] = "", *end = hex;
        uint8_t *b = read_all(hash_file, &n);
        if (b && n >= 16) { memcpy(hex, b, 16); hdr.code_hash = _strtoui64(hex, &end, 16); }
        if (end != hex + 16 || !hdr.code_hash) { fprintf(stderr, "psp2i_pack: %s does not start with 16 hex digits\n", hash_file); return 1; }
        free(b);
        printf("EBOOT code hash: %016llX (from %s)\n", (unsigned long long)hdr.code_hash, hash_file);
    } else {
        uint64_t n;
        uint8_t *b = read_all(eboot, &n);
        if (!b || disc_code_hash(b, (size_t)n, CODE_LO, CODE_HI, &hdr.code_hash) != 0) {
            fprintf(stderr, "psp2i_pack: %s is not a decrypted EBOOT\n", eboot);
            return 1;
        }
        free(b);
        printf("EBOOT code hash: %016llX\n", (unsigned long long)hdr.code_hash);
    }
    {
        time_t t = time(NULL);
        struct tm tmv;
        localtime_s(&tmv, &t);
        strftime(hdr.built, sizeof hdr.built, "%Y-%m-%d %H:%M", &tmv);
    }

    uint64_t stub_len;
    uint8_t *stub_b = read_all(stub, &stub_len);
    if (!stub_b) { fprintf(stderr, "psp2i_pack: cannot read %s\n", stub); return 1; }
    FILE *o = fopen(out, "wb");
    if (!o) { fprintf(stderr, "psp2i_pack: cannot write %s\n", out); return 1; }
    fwrite(stub_b, 1, (size_t)stub_len, o);
    free(stub_b);

    payload_entry *ent = (payload_entry *)calloc((size_t)g_n, sizeof *ent);
    const uint64_t table_end = sizeof hdr + (uint64_t)g_n * sizeof *ent;
    _fseeki64(o, (int64_t)(stub_len + table_end), SEEK_SET);   /* the data first; the table after */

    COMPRESSOR_HANDLE comp = NULL;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, NULL, &comp)) { fprintf(stderr, "psp2i_pack: no LZMS compressor\n"); return 1; }
    uint64_t at = table_end, total = 0, packed_total = 0;
    for (int i = 0; i < g_n; i++) {
        uint64_t n;
        uint8_t *b = read_all(g_items[i].src, &n);
        if (!b) { fprintf(stderr, "psp2i_pack: cannot read %s\n", g_items[i].src); return 1; }
        payload_entry *e = &ent[i];
        snprintf(e->path, sizeof e->path, "%s", g_items[i].dst);
        e->size = n;
        e->offset = at;
        SIZE_T need = 0, got = 0;
        uint8_t *z = NULL;
        if (n >= 1024) {
            Compress(comp, b, (SIZE_T)n, NULL, 0, &need);
            z = need ? (uint8_t *)malloc(need) : NULL;
            if (z && !Compress(comp, b, (SIZE_T)n, z, need, &got)) got = 0;
        }
        if (z && got && got < n) {
            e->method = PM_LZMS;
            e->packed = got;
            fwrite(z, 1, got, o);
        } else {
            e->method = PM_STORED;
            e->packed = n;
            fwrite(b, 1, (size_t)n, o);
        }
        free(z);
        free(b);
        at += e->packed;
        total += n;
        packed_total += e->packed;
        printf("  %-50s %10llu -> %10llu%s\n", e->path, (unsigned long long)n, (unsigned long long)e->packed, e->flags & PF_KEEP ? "  (kept if there)" : "");
    }
    CloseCompressor(comp);
    hdr.total_size = total;

    _fseeki64(o, (int64_t)stub_len, SEEK_SET);
    fwrite(&hdr, sizeof hdr, 1, o);
    fwrite(ent, sizeof *ent, (size_t)g_n, o);
    _fseeki64(o, 0, SEEK_END);
    payload_trailer tr;
    memset(&tr, 0, sizeof tr);
    memcpy(tr.magic, TRAILER_MAGIC, 16);
    tr.payload_offset = stub_len;
    tr.payload_size = at;
    fwrite(&tr, sizeof tr, 1, o);
    if (fclose(o) != 0) { fprintf(stderr, "psp2i_pack: write error on %s\n", out); return 1; }
    printf("%s: %d files, %.1f MB -> %.1f MB\n", out, g_n, total / 1048576.0, (packed_total + stub_len) / 1048576.0);
    return 0;
}
