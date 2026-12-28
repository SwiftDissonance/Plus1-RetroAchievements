/* "Add to Steam" (steam_shortcuts.h): a non-Steam shortcut in shortcuts.vdf.
 *
 * MIT License (see LICENSE at the repository root). */
#include "steam_shortcuts.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { T_MAP = 0x00, T_STR = 0x01, T_INT = 0x02, T_END = 0x08 };

/* ---- the CRC (CRC-32, reflected, polynomial 0xEDB88320, as the documentation's id) ---- */
static uint32_t crc32_of(const uint8_t *p, size_t n, uint32_t crc) {
    crc = ~crc;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) crc = crc & 1 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}
uint32_t steam_shortcut_appid(const char *exe_quoted, const char *name) {
    uint32_t c = crc32_of((const uint8_t *)exe_quoted, strlen(exe_quoted), 0);
    c = crc32_of((const uint8_t *)name, strlen(name), c);
    return c | 0x80000000u;
}

/* ---- reading: positions only, nothing is rebuilt ---- */
typedef struct { const uint8_t *p; size_t n, at; } rd;

static int rd_cstr(rd *r, const char **s) {   /* a NUL-terminated string at r->at */
    const uint8_t *z = memchr(r->p + r->at, 0, r->n - r->at);
    if (!z) return -1;
    *s = (const char *)(r->p + r->at);
    r->at = (size_t)(z - r->p) + 1;
    return 0;
}
/* Skips one value of type t (its key already read). 0, or -1 (cut short, or a type we don't know). */
static int skip_value(rd *r, int t, int depth) {
    const char *s;
    if (t == T_STR) return rd_cstr(r, &s);
    if (t == T_INT) { if (r->n - r->at < 4) return -1; r->at += 4; return 0; }
    if (t != T_MAP || depth > 32) return -1;
    for (;;) {
        if (r->at >= r->n) return -1;
        const int c = r->p[r->at++];
        if (c == T_END) return 0;
        if (rd_cstr(r, &s) != 0 || skip_value(r, c, depth + 1) != 0) return -1;
    }
}

/* One field of an entry, as found: its type, key and (strings) value. */
typedef struct { int type; char key[64]; const char *str; } field;

static int key_is(const char *a, const char *b) {   /* keys compared without case */
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

/* ---- writing ---- */
typedef struct { uint8_t *p; size_t n, cap; int bad; } wr;
static void put(wr *w, const void *b, size_t k) {
    if (w->bad) return;
    if (w->n + k > w->cap) {
        size_t c = w->cap ? w->cap * 2 : 4096;
        while (c < w->n + k) c *= 2;
        uint8_t *q = (uint8_t *)realloc(w->p, c);
        if (!q) { w->bad = 1; return; }
        w->p = q;
        w->cap = c;
    }
    memcpy(w->p + w->n, b, k);
    w->n += k;
}
static void put_byte(wr *w, int b) { const uint8_t c = (uint8_t)b; put(w, &c, 1); }
static void put_key(wr *w, int type, const char *key) { put_byte(w, type); put(w, key, strlen(key) + 1); }
static void put_str(wr *w, const char *key, const char *v) { put_key(w, T_STR, key); put(w, v, strlen(v) + 1); }
static void put_int(wr *w, const char *key, uint32_t v) {
    put_key(w, T_INT, key);
    const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    put(w, b, 4);
}

/* The value our entry gives a field, by its name. */
static void our_field(wr *w, const field *f, const char *name, const char *exe_q, const char *dir_q,
                      const char *icon, uint32_t appid) {
    if (f->type == T_STR) {
        const char *v = key_is(f->key, "appname") ? name : key_is(f->key, "exe") ? exe_q
                      : key_is(f->key, "startdir") ? dir_q : key_is(f->key, "icon") ? icon : "";
        put_str(w, f->key, v);
    } else if (f->type == T_INT) {
        const uint32_t v = key_is(f->key, "appid") ? appid
                         : key_is(f->key, "allowdesktopconfig") || key_is(f->key, "allowoverlay") ? 1u : 0u;
        put_int(w, f->key, v);
    } else {   /* a map (tags): empty */
        put_key(w, T_MAP, f->key);
        put_byte(w, T_END);
    }
}

int steam_shortcuts_add_mem(const uint8_t *in, size_t n, const char *name, const char *exe, const char *start_dir,
                            const char *icon, uint8_t **out, size_t *out_n, char *why, size_t why_cap) {
    *out = NULL;
    *out_n = 0;
    char exe_q[1100], dir_q[1100];
    snprintf(exe_q, sizeof exe_q, "\"%s\"", exe);        /* stored quoted, as documented */
    snprintf(dir_q, sizeof dir_q, "\"%s\"", start_dir);
    const uint32_t appid = steam_shortcut_appid(exe_q, name);
    static const uint8_t EMPTY[] = { T_MAP, 's','h','o','r','t','c','u','t','s', 0, T_END, T_END };
    if (!in || !n) { in = EMPTY; n = sizeof EMPTY; }

    rd r = { in, n, 0 };
    const char *k;
    if (r.n < 2 || r.p[r.at++] != T_MAP || rd_cstr(&r, &k) != 0 || !key_is(k, "shortcuts")) {
        snprintf(why, why_cap, "it does not start with the \"shortcuts\" map");
        return -1;
    }
    /* the entries: the first one's fields (the template), any with our program, the next free number */
    field tpl[48];
    int ntpl = 0, have_tpl = 0;
    long next = 0;
    for (;;) {
        if (r.at >= r.n) { snprintf(why, why_cap, "it ends inside the shortcuts"); return -1; }
        const int t = r.p[r.at++];
        if (t == T_END) break;
        const char *idx;
        if (rd_cstr(&r, &idx) != 0) { snprintf(why, why_cap, "it is cut short"); return -1; }
        if (t != T_MAP) {   /* not an entry: skipped, kept as it is */
            if (skip_value(&r, t, 1) != 0) { snprintf(why, why_cap, "it has a value of type 0x%02X we do not know", t); return -1; }
            continue;
        }
        char *e;
        const long v = strtol(idx, &e, 10);
        if (*idx && !*e && v >= next) next = v + 1;
        int dup = 0;
        for (;;) {
            if (r.at >= r.n) { snprintf(why, why_cap, "an entry is cut short"); return -1; }
            const int ft = r.p[r.at++];
            if (ft == T_END) break;
            const char *fk;
            if (rd_cstr(&r, &fk) != 0) { snprintf(why, why_cap, "an entry is cut short"); return -1; }
            const char *str = (const char *)(r.p + r.at);
            if (skip_value(&r, ft, 2) != 0) { snprintf(why, why_cap, "an entry has a value of type 0x%02X we do not know", ft); return -1; }
            if (ft == T_STR && key_is(fk, "exe") && (!strcmp(str, exe_q) || !strcmp(str, exe))) dup = 1;
            if (!have_tpl && ntpl < (int)(sizeof tpl / sizeof tpl[0])) {
                tpl[ntpl].type = ft;
                snprintf(tpl[ntpl].key, sizeof tpl[ntpl].key, "%s", fk);
                tpl[ntpl].str = NULL;
                ntpl++;
            }
        }
        if (ntpl) have_tpl = 1;
        if (dup) return 0;
    }
    const size_t insert_at = r.at - 1;   /* the shortcuts map's own end marker */
    if (r.at >= r.n || r.p[r.at] != T_END) { snprintf(why, why_cap, "it does not end as expected"); return -1; }

    if (!have_tpl) {   /* no entry yet: the documented fields (PROVENANCE.md, linux-setup) */
        static const struct { int t; const char *k; } DOC[] = {
            { T_STR, "appname" }, { T_STR, "exe" }, { T_STR, "StartDir" }, { T_STR, "icon" }, { T_STR, "ShortcutPath" },
            { T_STR, "LaunchOptions" }, { T_INT, "IsHidden" }, { T_INT, "AllowDesktopConfig" }, { T_INT, "AllowOverlay" },
            { T_INT, "OpenVR" }, { T_INT, "LastPlayTime" }, { T_MAP, "tags" } };
        ntpl = (int)(sizeof DOC / sizeof DOC[0]);
        for (int i = 0; i < ntpl; i++) { tpl[i].type = DOC[i].t; snprintf(tpl[i].key, sizeof tpl[i].key, "%s", DOC[i].k); }
    }
    wr w = { 0 };
    put(&w, in, insert_at);
    char idx[24];
    snprintf(idx, sizeof idx, "%ld", next);
    put_key(&w, T_MAP, idx);
    for (int i = 0; i < ntpl; i++) our_field(&w, &tpl[i], name, exe_q, dir_q, icon ? icon : "", appid);
    put_byte(&w, T_END);
    put(&w, in + insert_at, n - insert_at);
    if (w.bad) { free(w.p); snprintf(why, why_cap, "out of memory"); return -1; }
    *out = w.p;
    *out_n = w.n;
    return 1;
}

static uint8_t *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = NULL;
    size_t cap = 0, got = 0;
    for (;;) {
        if (got == cap) {
            cap = cap ? cap * 2 : 65536;
            uint8_t *q = (uint8_t *)realloc(b, cap);
            if (!q) { free(b); fclose(f); return NULL; }
            b = q;
        }
        const size_t r = fread(b + got, 1, cap - got, f);
        got += r;
        if (r == 0) break;
    }
    fclose(f);
    *n = got;
    return b;
}
static int write_file(const char *path, const uint8_t *p, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const int ok = fwrite(p, 1, n, f) == n;
    return fclose(f) == 0 && ok ? 0 : -1;
}

int steam_shortcuts_add_file(const char *vdf, const char *name, const char *exe, const char *start_dir,
                             const char *icon, char *why, size_t why_cap) {
    size_t n = 0;
    uint8_t *in = NULL;
    struct stat st;
    const int exists = stat(vdf, &st) == 0;
    if (exists && !(in = read_file(vdf, &n))) { snprintf(why, why_cap, "cannot read %s", vdf); return -1; }
    uint8_t *out;
    size_t out_n;
    const int r = steam_shortcuts_add_mem(in, n, name, exe, start_dir, icon, &out, &out_n, why, why_cap);
    if (r != 1) { free(in); return r; }
    char tmp[1200], bak[1200];
    if (exists) {   /* the backup first, never over an older one */
        const time_t t = time(NULL);
        struct tm tmv;
        localtime_r(&t, &tmv);
        char stamp[32];
        strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);
        snprintf(bak, sizeof bak, "%s.plus1-backup-%s", vdf, stamp);
        for (int i = 2; access(bak, F_OK) == 0 && i < 100; i++) snprintf(bak, sizeof bak, "%s.plus1-backup-%s-%d", vdf, stamp, i);
        if (write_file(bak, in, n) != 0) { snprintf(why, why_cap, "cannot write the backup %s", bak); free(in); free(out); return -1; }
    }
    snprintf(tmp, sizeof tmp, "%s.plus1-tmp", vdf);
    const int ok = write_file(tmp, out, out_n) == 0 && rename(tmp, vdf) == 0;
    if (!ok) { remove(tmp); snprintf(why, why_cap, "cannot write %s", vdf); }
    free(in);
    free(out);
    return ok ? 1 : -1;
}

int steam_running(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    const uid_t me = getuid();
    int found = 0;
    for (struct dirent *e; !found && (e = readdir(d)) != NULL;) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[300], comm[64] = "";
        snprintf(p, sizeof p, "/proc/%s", e->d_name);
        struct stat st;
        if (stat(p, &st) != 0 || st.st_uid != me) continue;
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
        fclose(f);
        if (!strcmp(comm, "steam")) found = 1;
    }
    closedir(d);
    return found;
}

int steam_config_dirs(const char *home, char (*dirs)[1024], int max) {
    static const char *const BASES[] = { ".local/share/Steam", ".steam/steam", ".steam/root",
                                         ".var/app/com.valvesoftware.Steam/.local/share/Steam" };
    char seen[8][PATH_MAX];
    int nseen = 0, n = 0;
    for (size_t b = 0; b < sizeof BASES / sizeof BASES[0]; b++) {
        char base[PATH_MAX], real[PATH_MAX];
        snprintf(base, sizeof base, "%s/%s/userdata", home, BASES[b]);
        if (!realpath(base, real)) continue;
        int dup = 0;
        for (int i = 0; i < nseen; i++) if (!strcmp(seen[i], real)) dup = 1;
        if (dup || nseen >= 8) continue;
        snprintf(seen[nseen++], PATH_MAX, "%s", real);
        DIR *d = opendir(real);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d)) != NULL && n < max;) {
            const char *s = e->d_name;
            int digits = *s != 0;
            for (const char *c = s; *c; c++) if (!isdigit((unsigned char)*c)) digits = 0;
            if (!digits || !strcmp(s, "0")) continue;     /* an account's number; 0 is no account */
            char cfg[1024];
            snprintf(cfg, sizeof cfg, "%s/%s/config", real, s);
            struct stat st;
            if (stat(cfg, &st) == 0 && S_ISDIR(st.st_mode)) snprintf(dirs[n++], 1024, "%s", cfg);
        }
        closedir(d);
    }
    return n;
}
