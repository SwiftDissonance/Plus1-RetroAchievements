

#include "psprecomp/hle.h"
#include "psprecomp/secrets.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#  include <direct.h>
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  define host_mkdir(p) _mkdir(p)
#else
#  include <sys/stat.h>
#  include <dirent.h>
#  define host_mkdir(p) mkdir(p, 0777)
#endif

enum { ST_NONE = 0, ST_INIT = 1, ST_RUNNING = 2, ST_FINISHED = 3, ST_SHUTDOWN = 4 };

#define SD_RESULT    0x1C
#define SD_MODE      0x30
#define SD_GAMENAME  0x3C
#define SD_SAVENAME  0x4C
#define SD_FILENAME  0x64
#define SD_DATABUF   0x74
#define SD_BUFSIZE   0x78
#define SD_DATASIZE  0x7C
#define SD_KEY       0x5DC
#define SD_SECUREVER 0x5EC
#define SD_SIZEINFO  0x5FC

#define SAVEDATA_LOAD_NO_DATA     0x80110307u
#define SAVEDATA_LOAD_ACCESS_ERR  0x80110305u
#define SAVEDATA_SAVE_ACCESS_ERR  0x80110385u
#define UTILITY_INVALID_PARAM     0x80110001u

static const psp_savedata_crypto *g_crypto;
void psp_savedata_set_crypto(const psp_savedata_crypto *c) { g_crypto = c; }

static void (*g_notice)(const char *text);
void psp_savedata_set_notice(void (*fn)(const char *text)) { g_notice = fn; }

static void sd_notice(const char *fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (g_notice) g_notice(line);
}

static int      g_status;
static uint32_t g_param;
static int      g_polls;

void psp_utility_reset(void) { g_status = ST_NONE; g_param = 0; g_polls = 0; }
int psp_utility_savedata_busy(void) { return g_status != ST_NONE; }
void psp_utility_init(void)  { psp_utility_reset(); }

#define SD_NAMELIST  0x60
#define SD_SFO       0x80
#define SFO_TITLE    0x000
#define SFO_SDTITLE  0x080
#define SFO_DETAIL   0x100
#define SFO_PARENTAL 0x500
#define SD_ICON0     0x584
#define SD_ICON1     0x594
#define SD_PIC1      0x5A4
#define SD_SND0      0x5B4

static void save_name(uint32_t p, char *out, size_t cap) {
    psp_str(p + SD_SAVENAME, out, cap);
    if (!strcmp(out, "<>")) out[0] = '\0';
}

static void savedir(uint32_t p, char *out, size_t cap) {
    char game[14], save[21];
    psp_str(p + SD_GAMENAME, game, sizeof game);
    save_name(p, save, sizeof save);
    snprintf(out, cap, "ms0:/PSP/SAVEDATA/%s%s", game, save);
}

static void trace_param(uint32_t p) {
    static int on = -1;
    if (on < 0) on = getenv("PSPRECOMP_SAVEDATA_TRACE") != NULL;
    if (!on) return;
    char game[14], save[21], file[14], title[129], sdtitle[129];
    psp_str(p + SD_GAMENAME, game, sizeof game);
    psp_str(p + SD_SAVENAME, save, sizeof save);
    psp_str(p + SD_FILENAME, file, sizeof file);
    psp_str(p + SD_SFO + SFO_TITLE, title, sizeof title);
    psp_str(p + SD_SFO + SFO_SDTITLE, sdtitle, sizeof sdtitle);
    fprintf(stderr, "savedata: param size 0x%X mode %u game '%s' save '%s' list 0x%08X file '%s'\n"
                    "          data 0x%08X bufSize %u dataSize %u; title '%s' savedataTitle '%s'\n"
                    "          icon0 %u bytes, icon1 %u, pic1 %u, snd0 %u\n",
            psp_read32(p), psp_read32(p + SD_MODE), game, save, psp_read32(p + SD_NAMELIST), file,
            psp_read32(p + SD_DATABUF), psp_read32(p + SD_BUFSIZE), psp_read32(p + SD_DATASIZE),
            title, sdtitle, psp_read32(p + SD_ICON0 + 8), psp_read32(p + SD_ICON1 + 8),
            psp_read32(p + SD_PIC1 + 8), psp_read32(p + SD_SND0 + 8));
}

static uint8_t *read_file(const char *host, uint32_t *len) {
    FILE *f = fopen(host, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    uint8_t *b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
    *len = b ? (uint32_t)fread(b, 1, n > 0 ? (size_t)n : 0, f) : 0;
    fclose(f);
    return b;
}

static const uint8_t *sfo_value(const uint8_t *sfo, uint32_t n, const char *key, uint32_t *len) {
    if (n < 20 || memcmp(sfo, "\0PSF", 4)) return NULL;
    uint32_t keys, data, count;
    memcpy(&keys, sfo + 8, 4); memcpy(&data, sfo + 12, 4); memcpy(&count, sfo + 16, 4);
    for (uint32_t i = 0; i < count && 20 + 16 * i + 16 <= n; i++) {
        const uint8_t *ix = sfo + 20 + 16 * i;
        uint16_t ko; uint32_t l, off;
        memcpy(&ko, ix, 2); memcpy(&l, ix + 4, 4); memcpy(&off, ix + 12, 4);
        if (keys + ko >= n || data + off + l > n) continue;
        if (strncmp((const char *)sfo + keys + ko, key, n - keys - ko)) continue;
        *len = l;
        return sfo + data + off;
    }
    return NULL;
}

static int has_key(uint32_t p) {
    if (psp_read32(p) < 1536) return 0;
    for (uint32_t i = 0; i < 16; i++) if (psp_read8(p + SD_KEY + i)) return 1;
    return 0;
}

static int file_mode_of(uint8_t flags) {
    return flags == 0 ? 0 : flags == 0x21 ? 3 : flags == 0x41 ? 5 : 1;
}

/* The mode of the save already in the game's save folder (0: none, or plain). */
static int sfo_file_mode(uint32_t p) {
    char dir[64], guest[96], host[1024];
    savedir(p, dir, sizeof dir);
    snprintf(guest, sizeof guest, "%s/PARAM.SFO", dir);
    psp_io_host_path(guest, host, sizeof host);
    uint32_t slen = 0, vl = 0;
    uint8_t *sfo = read_file(host, &slen);
    const uint8_t *v = sfo ? sfo_value(sfo, slen, "SAVEDATA_PARAMS", &vl) : NULL;
    const int m = v && vl ? file_mode_of(v[0]) : 0;
    free(sfo);
    return m;
}

/* With the game's key: the mode the save already has (3 or 5), else 5, what PPSSPP writes for
 * this game (the user's PPSSPP save: SAVEDATA_PARAMS flags 0x41). Without the key: mode 1. */
static int crypt_mode_for(uint32_t p) {
    if (!has_key(p)) return 1;
    const int m = sfo_file_mode(p);
    return m == 3 || m == 5 ? m : 5;
}

static void dump_key(uint32_t p) {
    static int done;
    const char *path = getenv("PSPRECOMP_SAVE_KEY_FILE");
    if (done || !path || !path[0] || !has_key(p)) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (uint32_t i = 0; i < 16; i++) fprintf(f, "%02X", psp_read8(p + SD_KEY + i));
    fprintf(f, "\n");
    fclose(f);
    done = 1;
}

static int read_save(uint32_t p, int quiet, uint8_t **out, uint32_t *out_len) {
    char dir[64], file[14], guest[96], host[1024];
    savedir(p, dir, sizeof dir);
    psp_str(p + SD_FILENAME, file, sizeof file);
    snprintf(guest, sizeof guest, "%s/%s", dir, file);
    psp_io_host_path(guest, host, sizeof host);
    uint32_t flen = 0;
    uint8_t *fdata = read_file(host, &flen);
    if (!fdata) return 1;

    snprintf(guest, sizeof guest, "%s/PARAM.SFO", dir);
    char shost[1024];
    psp_io_host_path(guest, shost, sizeof shost);
    uint32_t slen = 0, vl = 0;
    uint8_t *sfo = read_file(shost, &slen);
    int file_mode = 0;
    const uint8_t *v = sfo ? sfo_value(sfo, slen, "SAVEDATA_PARAMS", &vl) : NULL;
    if (v && vl) file_mode = file_mode_of(v[0]);
    if (!file_mode) {
        free(sfo);
        *out = fdata;
        *out_len = flen;
        return 0;
    }
    uint8_t hash[16], key[16];
    int have_hash = 0;
    const uint8_t *fl = sfo_value(sfo, slen, "SAVEDATA_FILE_LIST", &vl);
    for (uint32_t o = 0; fl && o + 32 <= vl; o += 32) {
        if (!strncmp((const char *)fl + o, file, 13)) {
            memcpy(hash, fl + o + 13, 16);
            for (int i = 0; i < 16; i++) have_hash |= hash[i] != 0;
            break;
        }
    }
    free(sfo);
    for (uint32_t i = 0; i < 16; i++) key[i] = psp_read8(p + SD_KEY + i);
    dump_key(p);
    const int keyed = has_key(p), want = crypt_mode_for(p);
    uint8_t *plain = NULL;
    uint32_t plen = 0;
    int rc = -1, used = file_mode;
    if (g_crypto && (file_mode <= 1 || keyed)) {
        rc = g_crypto->decrypt(file_mode, fdata, flen, keyed ? key : NULL, have_hash ? hash : NULL, &plain, &plen);
        if (rc && want != file_mode) { used = want; rc = g_crypto->decrypt(want, fdata, flen, keyed ? key : NULL, have_hash ? hash : NULL, &plain, &plen); }
        /* A hash that does not match means wrong keys, a wrong game key or a damaged file:
         * what decrypts is not the save. It is refused (the game sees no save, and saving over
         * it keeps a copy first). PSPRECOMP_SAVEDATA_IGNORE_HASH=1 loads it anyway, to recover
         * a save by hand. */
        if (rc && have_hash && getenv("PSPRECOMP_SAVEDATA_IGNORE_HASH") && atoi(getenv("PSPRECOMP_SAVEDATA_IGNORE_HASH"))) {
            used = file_mode;
            rc = g_crypto->decrypt(file_mode, fdata, flen, keyed ? key : NULL, NULL, &plain, &plen);
            if (!rc && !quiet) fprintf(stderr, "psprecomp: savedata %s/%s: hash mismatch, loaded anyway (PSPRECOMP_SAVEDATA_IGNORE_HASH)\n", dir, file);
        }
    }
    free(fdata);
    if (rc) {
        free(plain);

        if (!quiet) {
            fprintf(stderr, "psprecomp: savedata %s/%s is encrypted (mode %d) and cannot be read here (%s): "
                            "reported as no save; the file is left untouched\n", dir, file, file_mode,
                    !g_crypto ? "no keys" : file_mode > 1 && !keyed ? "the game gave no key" : "decryption failed");
            const char *name = strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir;
            sd_notice("Save %s can't be read: %s.", name,
                      !g_crypto ? "no keys\\psp_keys.txt" : file_mode > 1 && !keyed ? "the game gave no key"
                                                                            : "wrong keys or a damaged file");
            sd_notice("The game sees no save. Saving over it keeps a copy first.");
        }
        return 2;
    }
    if (!quiet) fprintf(stderr, "psprecomp: savedata %s/%s decrypted (mode %d, %u -> %u bytes)\n", dir, file, used, flen, plen);
    *out = plain;
    *out_len = plen;
    return 0;
}

static uint32_t do_load(uint32_t p) {
    uint8_t *data = NULL;
    uint32_t len = 0;
    if (read_save(p, 0, &data, &len) != 0) return SAVEDATA_LOAD_NO_DATA;
    uint32_t buf = psp_read32(p + SD_DATABUF), cap = psp_read32(p + SD_BUFSIZE);
    const uint32_t n = len < cap ? len : cap;
    for (uint32_t i = 0; i < n; i++) psp_write8(buf + i, data[i]);
    free(data);
    psp_write32(p + SD_DATASIZE, n);
    return 0;
}

static int write_guest(const char *host, uint32_t addr, uint32_t size) {
    FILE *f = fopen(host, "wb");
    if (!f) return -1;
    uint8_t chunk[4096];
    for (uint32_t done = 0; done < size;) {
        uint32_t n = size - done < sizeof chunk ? size - done : (uint32_t)sizeof chunk;
        for (uint32_t i = 0; i < n; i++) chunk[i] = psp_read8(addr + done + i);
        if (fwrite(chunk, 1, n, f) != n) { fclose(f); return -1; }
        done += n;
    }
    return fclose(f) == 0 ? 0 : -1;
}

typedef struct { const char *key; int is_int; const char *s; uint32_t v; uint32_t max; const uint8_t *bin; } sfo_entry;

static uint32_t build_sfo(uint8_t *buf, uint32_t cap, const sfo_entry *e, int n, uint32_t *params_off) {
    memset(buf, 0, cap);
    uint32_t keys = 20 + 16u * (uint32_t)n, klen = 0, dlen = 0;
    for (int i = 0; i < n; i++) klen += (uint32_t)strlen(e[i].key) + 1;
    uint32_t data = (keys + klen + 3) & ~3u;
    for (int i = 0; i < n; i++) dlen += (e[i].max + 3) & ~3u;
    if (data + dlen + 16 > cap) return 0;
    memcpy(buf, "\0PSF", 4);
    const uint32_t hdr[4] = { 0x00000101u, keys, data, (uint32_t)n };
    memcpy(buf + 4, hdr, 16);
    uint32_t ko = 0, dof = 0;
    for (int i = 0; i < n; i++) {
        uint8_t *ix = buf + 20 + 16 * i;
        uint16_t kofs = (uint16_t)ko, fmt = e[i].is_int == 1 ? 0x0404 : e[i].is_int == 2 ? 0x0004 : 0x0204;
        uint32_t len = e[i].is_int == 1 ? 4u : e[i].is_int == 2 ? e[i].max : (uint32_t)strlen(e[i].s) + 1;
        if (len > e[i].max) len = e[i].max;
        memcpy(ix, &kofs, 2); memcpy(ix + 2, &fmt, 2); memcpy(ix + 4, &len, 4);
        memcpy(ix + 8, &e[i].max, 4); memcpy(ix + 12, &dof, 4);
        memcpy(buf + keys + ko, e[i].key, strlen(e[i].key) + 1);
        if (e[i].is_int == 1) memcpy(buf + data + dof, &e[i].v, 4);
        else if (e[i].is_int == 2) { if (e[i].bin) memcpy(buf + data + dof, e[i].bin, len); }
        else memcpy(buf + data + dof, e[i].s, len);
        if (params_off && !strcmp(e[i].key, "SAVEDATA_PARAMS")) *params_off = data + dof;
        ko += (uint32_t)strlen(e[i].key) + 1;
        dof += (e[i].max + 3) & ~3u;
    }
    return data + dlen;
}

static int write_host(const char *host, const uint8_t *b, size_t n) {
    FILE *f = fopen(host, "wb");
    if (!f) return -1;
    int ok = fwrite(b, 1, n, f) == n;
    return fclose(f) == 0 && ok ? 0 : -1;
}

static int copy_file(const char *src, const char *dst) {
    uint32_t n = 0;
    uint8_t *d = read_file(src, &n);
    if (!d) return -1;
    FILE *f = fopen(dst, "wb");
    const int ok = f && fwrite(d, 1, n, f) == n;
    if (f) fclose(f);
    free(d);
    return ok ? 0 : -1;
}

static void mkdir_parents(char *path) {
    for (char *c = path + 1; *c; c++) {
        if (*c != '/' && *c != '\\') continue;
        const char keep = *c;
        *c = '\0';
        host_mkdir(path);
        *c = keep;
    }
    host_mkdir(path);
}

/* Every regular file of `src` (not its subfolders) into `dst`, each checked by its size. */
static int copy_dir_files(const char *src, const char *dst) {
    int copied = 0;
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", src);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char a[1400], b[1400];
        snprintf(a, sizeof a, "%s/%s", src, fd.cFileName);
        snprintf(b, sizeof b, "%s/%s", dst, fd.cFileName);
        struct stat sa, sb;
        if (copy_file(a, b) != 0 || stat(a, &sa) != 0 || stat(b, &sb) != 0 || sa.st_size != sb.st_size) {
            FindClose(h);
            return -1;
        }
        copied++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(src);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char a[1400], b[1400];
        snprintf(a, sizeof a, "%s/%s", src, e->d_name);
        struct stat sa, sb;
        if (stat(a, &sa) != 0 || !S_ISREG(sa.st_mode)) continue;
        snprintf(b, sizeof b, "%s/%s", dst, e->d_name);
        if (copy_file(a, b) != 0 || stat(b, &sb) != 0 || sa.st_size != sb.st_size) { closedir(d); return -1; }
        copied++;
    }
    closedir(d);
#endif
    return copied > 0 ? 0 : -1;
}

int psp_savedata_backup_dir(const char *src, const char *name, char *out, size_t cap) {
    char root[1024];
    psp_io_host_path("ms0:/PSP/SAVEDATA_BACKUP", root, sizeof root);
    mkdir_parents(root);
    const time_t now = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);
    int made = 0;
    for (int n = 1; n < 100 && !made; n++) {
        if (n == 1) snprintf(out, cap, "%s/%s_%s", root, name, stamp);
        else snprintf(out, cap, "%s/%s_%s_%d", root, name, stamp, n);
        struct stat st;
        if (stat(out, &st) == 0) continue;
        if (host_mkdir(out) != 0) return -1;
        made = 1;
    }
    return made ? copy_dir_files(src, out) : -1;
}

/* The folder's PARAM.SFO: its data is encrypted (SAVEDATA_PARAMS flags), and whether it carries
 * a console hash (+0x20): written by PPSSPP or a PSP. The port cannot make that hash (it needs a
 * console's own key), so a save it writes has none. */
static int folder_params(const char *dir, int *console_hash) {
    char guest[160], host[1024];
    snprintf(guest, sizeof guest, "%s/PARAM.SFO", dir);
    psp_io_host_path(guest, host, sizeof host);
    uint32_t slen = 0, vl = 0;
    uint8_t *sfo = read_file(host, &slen);
    const uint8_t *v = sfo ? sfo_value(sfo, slen, "SAVEDATA_PARAMS", &vl) : NULL;
    const int encrypted = v && vl && v[0] != 0;
    *console_hash = 0;
    for (uint32_t i = 0x20; v && i < 0x30 && i < vl; i++) *console_hash |= v[i] != 0;
    free(sfo);
    return encrypted;
}

/* Before the first write over a save, a copy of it, in a new backup folder each time
 * (psp_savedata_backup_dir), when it is encrypted and either
 *  - this run cannot read it (no keys, wrong keys, damaged): never written over without a copy;
 *  - or it was written by PPSSPP or a PSP (it has a console hash): the user keeps a save those
 *    load, whatever they make of the port's (which has no console hash).
 * Returns 0 to go on saving, -1 to refuse (no copy could be made of an unreadable save). */
static int keep_before_write(uint32_t p, const char *dir) {
    int console_hash = 0;
    if (!folder_params(dir, &console_hash)) return 0;
    uint8_t *old = NULL;
    uint32_t olen = 0;
    const int rc = read_save(p, 1, &old, &olen);
    free(old);
    if (rc == 0 && !console_hash) return 0;
    char src[1024], bdir[1024];
    psp_io_host_path(dir, src, sizeof src);
    const char *name = strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir;
    const char *shown;
    if (psp_savedata_backup_dir(src, name, bdir, sizeof bdir) != 0) {
        if (rc == 0) {
            fprintf(stderr, "psprecomp: savedata %s (written by PPSSPP or a PSP): no copy could be made before saving over it\n", dir);
            sd_notice("Save %s: no copy of PPSSPP's save could be made. See the log.", name);
            return 0;
        }
        fprintf(stderr, "psprecomp: savedata %s is encrypted, cannot be read here and could not be backed up: "
                        "NOT saved (the save is left as it is)\n", dir);
        sd_notice("NOT saved: save %s can't be read and no copy of it could be made.", name);
        return -1;
    }
    shown = strstr(bdir, "SAVEDATA_BACKUP");
    if (rc == 0) {
        fprintf(stderr, "psprecomp: savedata %s was written by PPSSPP or a PSP (it has a console hash): kept a copy in %s "
                        "before the port's first save over it\n", dir, bdir);
        sd_notice("Save %s from PPSSPP/PSP: a copy is kept in %s", name, shown ? shown : bdir);
    } else {
        fprintf(stderr, "psprecomp: savedata %s is encrypted and cannot be read here: kept a copy in %s "
                        "before saving over it\n", dir, bdir);
        sd_notice("Save %s: a copy is kept in %s", name, shown ? shown : bdir);
    }
    return 0;
}

static uint32_t do_save(uint32_t p) {
    char dir[64], file[14], guest[96], host[1024];
    savedir(p, dir, sizeof dir);
    psp_str(p + SD_FILENAME, file, sizeof file);
    if (!file[0]) return SAVEDATA_SAVE_ACCESS_ERR;

    psp_io_host_path(dir, host, sizeof host);
    for (char *c = host + 1; *c; c++) {
        if (*c != '/' && *c != '\\') continue;
        const char keep = *c;
        *c = '\0';
        host_mkdir(host);
        *c = keep;
    }
    host_mkdir(host);
    dump_key(p);
    if (keep_before_write(p, dir) != 0) return SAVEDATA_SAVE_ACCESS_ERR;

    snprintf(guest, sizeof guest, "%s/%s", dir, file);
    psp_io_host_path(guest, host, sizeof host);

    const uint32_t dbuf = psp_read32(p + SD_DATABUF), dsize = psp_read32(p + SD_DATASIZE);
    int mode = g_crypto ? crypt_mode_for(p) : 0;
    uint8_t hash[16] = { 0 };
    uint8_t *enc = NULL;
    uint32_t elen = 0;
    if (mode && dsize) {
        uint8_t *plain = (uint8_t *)malloc(dsize), key[16];
        for (uint32_t i = 0; i < 16; i++) key[i] = psp_read8(p + SD_KEY + i);
        if (plain) psp_mem_read_block(plain, dbuf, dsize);
        const int rc = plain ? g_crypto->encrypt(mode, plain, dsize, mode > 1 ? key : NULL, &enc, &elen, hash) : -1;
        if (rc == 1) fprintf(stderr, "psprecomp: savedata %s: mode %d is not written encrypted -- writing it plain\n", guest, mode);
        else if (rc != 0) fprintf(stderr, "psprecomp: savedata %s: encryption failed -- writing it plain\n", guest);
        if (rc != 0) { free(enc); enc = NULL; mode = 0; }
        free(plain);
    }
    if (!mode || !dsize) { mode = 0; memset(hash, 0, sizeof hash); }
    if (enc) {
        const int wr = write_host(host, enc, elen);
        free(enc);
        if (wr != 0) return SAVEDATA_SAVE_ACCESS_ERR;
        fprintf(stderr, "psprecomp: savedata %s written encrypted (mode %d, %u bytes)\n", guest, mode, elen);
    }
    if (!mode && write_guest(host, dbuf, dsize) != 0)
        return SAVEDATA_SAVE_ACCESS_ERR;

    static const struct { uint32_t off; const char *name; } EXTRA[4] = {
        { SD_ICON0, "ICON0.PNG" }, { SD_ICON1, "ICON1.PMF" }, { SD_PIC1, "PIC1.PNG" }, { SD_SND0, "SND0.AT3" } };
    for (int i = 0; i < 4; i++) {
        uint32_t buf = psp_read32(p + EXTRA[i].off), size = psp_read32(p + EXTRA[i].off + 8);
        if (!buf || !size) continue;
        snprintf(guest, sizeof guest, "%s/%s", dir, EXTRA[i].name);
        psp_io_host_path(guest, host, sizeof host);
        if (write_guest(host, buf, size) != 0) return SAVEDATA_SAVE_ACCESS_ERR;
    }

    char game[14], save[21], title[129], sdtitle[129], detail[1025], dirname[64];
    psp_str(p + SD_GAMENAME, game, sizeof game);
    save_name(p, save, sizeof save);
    snprintf(dirname, sizeof dirname, "%s%s", game, save);
    psp_str(p + SD_SFO + SFO_TITLE, title, sizeof title);
    psp_str(p + SD_SFO + SFO_SDTITLE, sdtitle, sizeof sdtitle);
    psp_str(p + SD_SFO + SFO_DETAIL, detail, sizeof detail);

    static uint8_t file_list[99 * 32];
    memset(file_list, 0, sizeof file_list);
    snprintf((char *)file_list, 13, "%s", file);
    memcpy(file_list + 13, hash, 16);
    const sfo_entry sfo[8] = {
        { "CATEGORY",           0, "MS",    0, 4, NULL },
        { "PARENTAL_LEVEL",     1, NULL,    psp_read8(p + SD_SFO + SFO_PARENTAL), 4, NULL },
        { "SAVEDATA_DETAIL",    0, detail,  0, 1024, NULL },
        { "SAVEDATA_DIRECTORY", 0, dirname, 0, 64, NULL },
        { "SAVEDATA_FILE_LIST", 2, NULL,    0, sizeof file_list, file_list },
        { "SAVEDATA_PARAMS",    2, NULL,    0, 128, NULL },
        { "SAVEDATA_TITLE",     0, sdtitle, 0, 128, NULL },
        { "TITLE",              0, title,   0, 128, NULL },
    };
    static uint8_t sbuf[8192];
    uint32_t params_off = 0;
    const uint32_t ssize = build_sfo(sbuf, sizeof sbuf, sfo, 8, &params_off);
    if (!ssize) return SAVEDATA_SAVE_ACCESS_ERR;
    if (mode && params_off) g_crypto->sfo_hash(sbuf, ssize, params_off, mode);
    snprintf(guest, sizeof guest, "%s/PARAM.SFO", dir);
    psp_io_host_path(guest, host, sizeof host);
    if (write_host(host, sbuf, ssize) != 0) return SAVEDATA_SAVE_ACCESS_ERR;
    return 0;
}

#define SAVEDATA_RW_NO_DATA 0x80110327u

#define SI_NSECURE   0
#define SI_NNORMAL   4
#define SI_SECURE    8
#define SI_NORMAL    12
#define SI_SECTOR    16
#define SI_FREESECT  20
#define SI_FREEKB    24
#define SI_FREESTR   28
#define SI_NEEDKB    36
#define SI_NEEDSTR   40
#define SI_OVERKB    48
#define SI_OVERSTR   52

#define MS_SECTOR    0x8000u
#define MS_FREE      (1024ull * 1024 * 1024)

static void space_text(uint64_t bytes, int round_up, char out[8]) {
    static const char *const suf[] = { "B", "KB", "MB", "GB" };
    char t[24];
    int i = 0;
    while (i < 3 && bytes >= 1024) { if (round_up) bytes += 1023; bytes /= 1024; i++; }
    snprintf(t, sizeof t, "%llu %s", (unsigned long long)bytes, suf[i]);
    memcpy(out, t, 7);
    out[7] = '\0';
}

static void write_text(uint32_t at, const char s[8]) {
    for (uint32_t i = 0; i < 8; i++) psp_write8(at + i, (uint8_t)s[i]);
}

static uint32_t do_getsize(uint32_t p) {
    char guest[64], host[1024];
    savedir(p, guest, sizeof guest);
    psp_io_host_path(guest, host, sizeof host);
    struct stat st;
    int exists = stat(host, &st) == 0;
    if (exists) {
        uint8_t *d = NULL;
        uint32_t n = 0;
        if (read_save(p, 1, &d, &n) == 2) exists = 0;
        else free(d);
    }

    uint32_t si = psp_read32(p + SD_SIZEINFO);
    if (si) {

        uint64_t write = 0, overwrite = 0;
        for (int list = 0; list < 2; list++) {
            uint32_t n = psp_read32(si + (list ? SI_NNORMAL : SI_NSECURE));
            uint32_t e = psp_read32(si + (list ? SI_NORMAL : SI_SECURE));
            for (uint32_t k = 0; k < n && k < 64 && e; k++, e += 24) {
                write += (uint64_t)psp_read32(e) | ((uint64_t)psp_read32(e + 4) << 32);
                char name[17], fpath[1100];
                psp_str(e + 8, name, sizeof name);
                snprintf(fpath, sizeof fpath, "%s/%s", host, name);
                struct stat fs;
                if (exists && stat(fpath, &fs) == 0) overwrite += (uint64_t)fs.st_size;
            }
        }
        char txt[8];
        psp_write32(si + SI_SECTOR, MS_SECTOR);
        psp_write32(si + SI_FREESECT, (uint32_t)(MS_FREE / MS_SECTOR));
        psp_write32(si + SI_FREEKB, (uint32_t)(MS_FREE / 1024));
        space_text(MS_FREE, 0, txt);
        write_text(si + SI_FREESTR, txt);
        uint64_t need = write > overwrite + MS_FREE ? write - overwrite - MS_FREE : 0;
        psp_write32(si + SI_NEEDKB, (uint32_t)((need + 1023) / 1024));
        space_text(need, 1, txt);
        write_text(si + SI_NEEDSTR, txt);
        psp_write32(si + SI_OVERKB, (uint32_t)((need + 1023) / 1024));
        write_text(si + SI_OVERSTR, txt);
    }
    return exists ? 0 : SAVEDATA_RW_NO_DATA;
}

#define SD_MSFREE   0x5D0
#define SD_MSDATA   0x5D4
#define SD_UTILDATA 0x5D8
#define SAVEDATA_SIZES_NO_DATA 0x801103C7u

static void write_used(uint32_t at, uint64_t bytes) {
    char txt[8];
    const uint64_t clusters = (bytes + MS_SECTOR - 1) / MS_SECTOR;
    psp_write32(at + 0, (uint32_t)clusters);
    psp_write32(at + 4, (uint32_t)((bytes + 1023) / 1024));
    space_text(bytes, 1, txt);
    write_text(at + 8, txt);
    psp_write32(at + 16, (uint32_t)(clusters * (MS_SECTOR / 1024)));
    space_text(clusters * MS_SECTOR, 1, txt);
    write_text(at + 20, txt);
}

static int64_t dir_bytes(const char *host) {
    struct stat st;
    if (stat(host, &st) != 0) return -1;
    int64_t total = 0;
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", host);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        total += (int64_t)((sz + MS_SECTOR - 1) / MS_SECTOR * MS_SECTOR);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(host);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char f[1400];
        struct stat fs;
        snprintf(f, sizeof f, "%s/%s", host, e->d_name);
        if (stat(f, &fs) == 0 && S_ISREG(fs.st_mode))
            total += (int64_t)(((uint64_t)fs.st_size + MS_SECTOR - 1) / MS_SECTOR * MS_SECTOR);
    }
    closedir(d);
#endif
    return total;
}

static uint32_t do_sizes(uint32_t p) {
    uint32_t result = 0;
    const uint32_t msfree = psp_read32(p + SD_MSFREE), msdata = psp_read32(p + SD_MSDATA),
                   util = psp_read32(p + SD_UTILDATA);
    if (msfree) {
        char txt[8];
        psp_write32(msfree + 0, MS_SECTOR);
        psp_write32(msfree + 4, (uint32_t)(MS_FREE / MS_SECTOR));
        psp_write32(msfree + 8, (uint32_t)(MS_FREE / 1024));
        space_text(MS_FREE, 0, txt);
        write_text(msfree + 12, txt);
    }
    if (msdata) {
        char game[14], save[21], guest[80], host[1024];
        psp_str(msdata, game, sizeof game);
        psp_str(msdata + 16, save, sizeof save);
        if (!strcmp(save, "<>")) save[0] = '\0';
        snprintf(guest, sizeof guest, "ms0:/PSP/SAVEDATA/%s%s", game, save);
        psp_io_host_path(guest, host, sizeof host);
        const int64_t bytes = dir_bytes(host);
        if (bytes < 0) {
            result = SAVEDATA_SIZES_NO_DATA;
            for (uint32_t i = 0; i < 28; i += 4) psp_write32(msdata + 0x24 + i, 0);
        } else {
            write_used(msdata + 0x24, (uint64_t)bytes + MS_SECTOR);
        }
        fprintf(stderr, "psprecomp: savedata sizes: %s %s\n", guest, bytes < 0 ? "absent" : "present");
    }
    if (util) {
        const uint64_t data = psp_read32(p + SD_DATASIZE);
        write_used(util, (data + MS_SECTOR - 1) / MS_SECTOR * MS_SECTOR + 2 * (uint64_t)MS_SECTOR);
    }
    return result;
}

static void hle_SavedataInitStart(void) {
    const uint64_t t0 = psp_sched_now_us();
    uint32_t p = psp_arg(0);
    if (g_status != ST_NONE) { psp_ret(0x80110002u); return; }
    g_param = p;
    if (has_key(p)) {   /* so that a crash report can leave it out (secrets.h) */
        uint8_t key[16];
        for (uint32_t i = 0; i < 16; i++) key[i] = psp_read8(p + SD_KEY + i);
        psp_secret_add(key, 1);
    }
    uint32_t mode = psp_read32(p + SD_MODE);
    trace_param(p);
    char dir[64], file[14];
    savedir(p, dir, sizeof dir);
    psp_str(p + SD_FILENAME, file, sizeof file);
    uint32_t result;
    switch (mode) {
    case 0: case 2: result = do_load(p); break;
    case 1: case 3: result = do_save(p); break;
    case 8:         result = do_sizes(p); break;
    case 22:        result = do_getsize(p); break;
    default:
        result = UTILITY_INVALID_PARAM;
        fprintf(stderr, "psprecomp: sceUtilitySavedata mode %u not implemented (%s/%s)\n", mode, dir, file);
        break;
    }
    fprintf(stderr, "psprecomp: sceUtilitySavedata mode %u %s/%s -> 0x%08X (%.1f ms)\n", mode, dir, file, result,
            (psp_sched_now_us() - t0) / 1000.0);
    psp_write32(p + SD_RESULT, result);
    g_status = ST_INIT;
    g_polls = 0;
    psp_ret(0);
}

static void hle_SavedataGetStatus(void) {
    int s = g_status;
    if (g_status == ST_INIT) g_status = ST_RUNNING;
    else if (g_status == ST_RUNNING) g_status = ST_FINISHED;
    else if (g_status == ST_SHUTDOWN) g_status = ST_NONE;
    psp_ret((uint32_t)s);
}

static void hle_SavedataUpdate(void) { psp_ret(0); }

static void hle_SavedataShutdownStart(void) {
    if (g_status != ST_FINISHED) { psp_ret(0x80110005u); return; }
    g_status = ST_SHUTDOWN;
    psp_ret(0);
}

void psp_utility_register(void) {
    psp_hle_register(0x50C4CD57, "sceUtility", "sceUtilitySavedataInitStart",     hle_SavedataInitStart);
    psp_hle_register(0x8874DBE0, "sceUtility", "sceUtilitySavedataGetStatus",     hle_SavedataGetStatus);
    psp_hle_register(0x9790B33C, "sceUtility", "sceUtilitySavedataShutdownStart", hle_SavedataShutdownStart);
    psp_hle_register(0xD4B95FFB, "sceUtility", "sceUtilitySavedataUpdate",        hle_SavedataUpdate);
}
