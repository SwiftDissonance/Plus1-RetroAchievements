/* The server's administration: one set of operations (kick, bans, announcements, reload, stop)
 * for the console, the server window and anything later; the audit log; the command line.
 *
 * Files, in the data folder (docs/server-admin.md):
 *   bans.txt   the bans in force, one per line (tab-separated), rewritten on every change;
 *   audit.log  one line per admin operation, appended; moved to audit.old.log past 8 MB.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define mkdir_one(d) _mkdir(d)
#else
#include <sys/types.h>
#define mkdir_one(d) mkdir(d, 0755)
#endif

#define AUDIT_ROTATE (8LL * 1024 * 1024)

/* ---- Small helpers ----------------------------------------------------------------------- */

static void say(char *out, size_t cap, const char *fmt, ...) {
    if (!out || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, cap, fmt, ap);
    va_end(ap);
}

/* Append to `out` (the command line's answer); stops quietly when full. */
static void add(char *out, size_t cap, const char *fmt, ...) {
    if (!out || !cap) return;
    const size_t used = strlen(out);
    if (used + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out + used, cap - used, fmt, ap);
    va_end(ap);
}

/* A field for a tab-separated file: no tabs, no line breaks. */
static void field(char *dst, size_t cap, const char *src) {
    size_t n = 0;
    for (; src && *src && n + 1 < cap; src++) dst[n++] = (*src == '\t' || *src == '\r' || *src == '\n') ? ' ' : *src;
    dst[n] = '\0';
}

static int has_text(const char *hay, const char *needle) {
    if (!needle || !*needle) return 1;
    const size_t nl = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < nl && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return 1;
    }
    return 0;
}

static void data_path(const p2s_server *s, const char *file, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", s->cfg.data_dir[0] ? s->cfg.data_dir : ".", file);
}

/* Make the data folder (and its parents) when missing. */
void admin_make_data_dir(const p2s_server *s) {
    char d[P2S_PATH_MAX];
    snprintf(d, sizeof d, "%s", s->cfg.data_dir);
    for (char *p = d + 1; *p; p++)
        if (*p == '/' || *p == '\\') {
            const char c = *p;
            *p = '\0';
            if (p[-1] != ':') mkdir_one(d);
            *p = c;
        }
    if (d[0]) mkdir_one(d);
}

static void local_time(uint64_t ms, char *out, size_t cap) {
    const time_t t = (time_t)(ms / 1000u);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    snprintf(out, cap, "%04d-%02d-%02d %02d:%02d:%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour,
             tmv.tm_min, tmv.tm_sec);
}

/* "2 d 3 h", "1 h 5 min", "12 min", "40 s". */
static void span_text(uint64_t ms, char *out, size_t cap) {
    const uint64_t s = (ms + 999) / 1000, m = (s + 59) / 60;
    if (s < 60) snprintf(out, cap, "%llu s", (unsigned long long)s);
    else if (m < 60) snprintf(out, cap, "%llu min", (unsigned long long)m);
    else if (m < 24 * 60) {
        if (m % 60) snprintf(out, cap, "%llu h %llu min", (unsigned long long)(m / 60), (unsigned long long)(m % 60));
        else snprintf(out, cap, "%llu h", (unsigned long long)(m / 60));
    } else {
        const uint64_t h = (m + 59) / 60;
        if (h % 24) snprintf(out, cap, "%llu d %llu h", (unsigned long long)(h / 24), (unsigned long long)(h % 24));
        else snprintf(out, cap, "%llu d", (unsigned long long)(h / 24));
    }
}

static session *by_sid(p2s_server *s, uint32_t sid) {
    for (int i = 0; i < s->nsessions; i++)
        if (s->sessions[i].state == S_READY && s->sessions[i].sid == sid) return &s->sessions[i];
    return NULL;
}

/* ---- ASCII for the game's font -------------------------------------------------------------
 * Latin letters lose their accents; the typographic quotes, dashes, ellipsis and the no-break
 * space become their ASCII forms; everything else is '?'. Line breaks and tabs become spaces. */

static const char LATIN1[] = "AAAAAA*CEEEEIIIIDNOOOOO?OUUUUY?*aaaaaa*ceeeeiiiidnooooo?ouuuuy?y";   /* U+00C0-00FF */
static const char LATIN_A[] = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIi**JjKkkLlLlLlLlLlNnNnNnnNnOoOoOo**"
                              "RrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";                         /* U+0100-017F */

static const char *fold(uint32_t c, char one[2]) {
    switch (c) {
    case 0xC6: return "AE";
    case 0xE6: return "ae";
    case 0xDF: return "ss";
    case 0x132: return "IJ";
    case 0x133: return "ij";
    case 0x152: return "OE";
    case 0x153: return "oe";
    case 0xA0: return " ";
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return "'";
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: case 0xAB: case 0xBB: return "\"";
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return "-";
    case 0x2026: return "...";
    default: break;
    }
    if (c == '\t' || c == '\r' || c == '\n') return " ";
    if (c >= 0x20 && c < 0x7F) { one[0] = (char)c; one[1] = 0; return one; }
    if (c >= 0xC0 && c <= 0xFF) { one[0] = LATIN1[c - 0xC0]; one[1] = 0; return one; }
    if (c >= 0x100 && c <= 0x17F) { one[0] = LATIN_A[c - 0x100]; one[1] = 0; return one; }
    return "?";
}

/* UTF-8 -> what the game's font shows. Returns the full length; `out` gets what fits. */
static size_t to_ascii(const char *in, char *out, size_t cap) {
    size_t n = 0;
    const uint8_t *p = (const uint8_t *)(in ? in : "");
    while (*p) {
        uint32_t c;
        int k;
        if (p[0] < 0x80) { c = p[0]; k = 1; }
        else if ((p[0] & 0xE0) == 0xC0) { c = p[0] & 0x1Fu; k = 2; }
        else if ((p[0] & 0xF0) == 0xE0) { c = p[0] & 0x0Fu; k = 3; }
        else if ((p[0] & 0xF8) == 0xF0) { c = p[0] & 0x07u; k = 4; }
        else { c = 0xFFFD; k = 1; }
        for (int i = 1; i < k && k > 1; i++) {
            if ((p[i] & 0xC0) != 0x80) { c = 0xFFFD; k = i; break; }
            c = c << 6 | (p[i] & 0x3Fu);
        }
        p += k;
        char one[2];
        const char *f = fold(c, one);
        for (; *f; f++) {
            if (out && n + 1 < cap) out[n] = *f;
            n++;
        }
    }
    if (out && cap) out[n < cap ? n : cap - 1] = '\0';
    return n;
}

/* One line, trimmed, with runs of spaces kept as typed. */
static size_t ascii_line(const char *in, char *out, size_t cap) {
    char *tmp = (char *)malloc(4 * (in ? strlen(in) : 0) + 8);
    if (!tmp) { if (cap) out[0] = 0; return 0; }
    to_ascii(in, tmp, 4 * (in ? strlen(in) : 0) + 8);
    char *a = tmp;
    while (*a == ' ') a++;
    size_t n = strlen(a);
    while (n && a[n - 1] == ' ') a[--n] = '\0';
    snprintf(out, cap, "%s", a);
    free(tmp);
    return n;
}

int p2s_announce_preview(const char *text, char *ascii, size_t cap, uint32_t *ms) {
    char buf[4 * 1024];
    const size_t n = ascii_line(text, buf, sizeof buf);
    if (ascii && cap) snprintf(ascii, cap, "%s", buf);
    const size_t shown = n > P2S_ANNOUNCE_MAX ? P2S_ANNOUNCE_MAX : n;
    if (ms) *ms = 8000u + (uint32_t)(shown * 6000u / P2S_ANNOUNCE_MAX);   /* 8-14 s, longer for longer text */
    return (int)n;
}

static const struct { const char *name; uint32_t rgb; } COLOURS[] = {
    { "white", 0xFFFFFFu }, { "yellow", P2S_ANNOUNCE_COLOUR }, { "orange", 0xFFA040u }, { "red", 0xFF5050u },
    { "pink", 0xFF80C0u }, { "purple", 0xB080FFu }, { "blue", 0x60A0FFu }, { "cyan", 0x60E0E0u },
    { "green", 0x60E060u }, { "grey", 0xC0C0C0u }, { "gray", 0xC0C0C0u },
};

int p2s_colour(const char *text, uint32_t *rgb) {
    if (!text) return -1;
    const char *t = text[0] == '#' ? text + 1 : text;
    for (size_t i = 0; i < sizeof COLOURS / sizeof COLOURS[0]; i++) {
        const char *a = t, *b = COLOURS[i].name;
        while (*a && tolower((unsigned char)*a) == *b) { a++; b++; }
        if (!*a && !*b) { *rgb = COLOURS[i].rgb; return 0; }
    }
    if (text[0] != '#' || strlen(t) != 6) return -1;
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) {
        const int c = tolower((unsigned char)t[i]);
        if (!isxdigit(c)) return -1;
        v = v << 4 | (uint32_t)(isdigit(c) ? c - '0' : c - 'a' + 10);
    }
    *rgb = v;
    return 0;
}

static const char *colour_name(uint32_t rgb, char *buf, size_t cap) {
    for (size_t i = 0; i < sizeof COLOURS / sizeof COLOURS[0]; i++)
        if (COLOURS[i].rgb == rgb) return COLOURS[i].name;
    snprintf(buf, cap, "#%06X", rgb & 0xFFFFFFu);
    return buf;
}

/* ---- The audit log ----------------------------------------------------------------------- */

void admin_audit(p2s_server *s, const char *by, const char *action, const char *target, int ok, const char *detail) {
    char fby[32], ftarget[96], fdetail[200], when[32], path[P2S_PATH_MAX + 32];
    field(fby, sizeof fby, by && *by ? by : "?");
    field(ftarget, sizeof ftarget, target ? target : "");
    field(fdetail, sizeof fdetail, detail ? detail : "");
    const uint64_t now = p2s_now_ms();
    local_time(now, when, sizeof when);
    data_path(s, "audit.log", path, sizeof path);
    FILE *f = fopen(path, "ab");
    if (!f) { admin_make_data_dir(s); f = fopen(path, "ab"); }
    if (f) {
        fprintf(f, "%llu\t%s\t%s\t%s\t%s\t%s\t%s\n", (unsigned long long)now, when, fby, action, ok ? "ok" : "failed",
                ftarget, fdetail);
        fclose(f);
    } else slog(s, 1, "the audit log %s cannot be written (%s)", path, strerror(errno));
    char line[400];
    snprintf(line, sizeof line, "%s: %s %s%s%s%s%s", fby, action, ftarget, ok ? "" : " (failed)", fdetail[0] ? ": " : "",
             fdetail, "");
    slog(s, 0, "admin: %s", line);
    sevent(s, P2S_EV_ADMIN, NULL, 0, ok, line);
}

static int parse_audit(char *line, p2s_audit_entry *e) {
    char *f[7];
    int n = 0;
    f[n++] = line;
    for (char *p = line; *p && n < 7; p++)
        if (*p == '\t') { *p = '\0'; f[n++] = p + 1; }
    if (n < 7) return -1;
    char *nl = strpbrk(f[6], "\r\n");
    if (nl) *nl = '\0';
    memset(e, 0, sizeof *e);
    e->ms = strtoull(f[0], NULL, 10);
    snprintf(e->by, sizeof e->by, "%s", f[2]);
    snprintf(e->action, sizeof e->action, "%s", f[3]);
    e->ok = !strcmp(f[4], "ok");
    snprintf(e->target, sizeof e->target, "%s", f[5]);
    snprintf(e->detail, sizeof e->detail, "%s", f[6]);
    return 0;
}

int p2s_audit(p2s_server *s, const char *filter, p2s_audit_entry *out, int max) {
    if (!out || max <= 0) return 0;
    char path[P2S_PATH_MAX + 32];
    data_path(s, "audit.log", path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    /* A ring of the last `max` matches, then reversed: newest first. */
    p2s_audit_entry *ring = (p2s_audit_entry *)malloc((size_t)max * sizeof *ring);
    if (!ring) { fclose(f); return 0; }
    long long seen = 0;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        if (!has_text(line, filter)) continue;
        if (parse_audit(line, &ring[seen % max]) == 0) seen++;
    }
    fclose(f);
    const int n = seen < max ? (int)seen : max;
    for (int i = 0; i < n; i++) out[i] = ring[(seen - 1 - i) % max];
    free(ring);
    return n;
}

/* ---- Bans -------------------------------------------------------------------------------- */

static int parse_device(const char *t, uint8_t dev[16]) {
    if (strlen(t) != 32) return -1;
    for (int i = 0; i < 16; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            const int c = tolower((unsigned char)t[2 * i + k]);
            if (!isxdigit(c)) return -1;
            v = v << 4 | (unsigned)(isdigit(c) ? c - '0' : c - 'a' + 10);
        }
        dev[i] = (uint8_t)v;
    }
    return 0;
}

/* "a.b.c.d" or "a.b.c.d/bits": the address and the mask. */
static int parse_ip(const char *t, uint32_t *ip, uint32_t *mask) {
    unsigned a[4];
    int bits = 32, used = 0;
    if (sscanf(t, "%u.%u.%u.%u%n", &a[0], &a[1], &a[2], &a[3], &used) != 4) return -1;
    if (t[used] == '/') {
        char *end = NULL;
        bits = (int)strtol(t + used + 1, &end, 10);
        if (!end || end == t + used + 1 || *end || bits < 1 || bits > 32) return -1;   /* /0 would be everyone */
    } else if (t[used]) return -1;
    for (int i = 0; i < 4; i++) if (a[i] > 255) return -1;
    *mask = bits == 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> bits);
    *ip = (a[0] << 24 | a[1] << 16 | a[2] << 8 | a[3]) & *mask;
    return 0;
}

static int normalize_target(int kind, const char *in, char *out, size_t cap) {
    if (kind == P2S_BAN_ACCOUNT) {
        if (!po_account_name_ok(in)) return -1;
        size_t n = 0;
        for (; in[n] && n + 1 < cap; n++) out[n] = (char)tolower((unsigned char)in[n]);
        out[n] = '\0';
        return 0;
    }
    if (kind == P2S_BAN_DEVICE) {
        uint8_t d[16];
        if (parse_device(in, d) != 0) return -1;
        for (int i = 0; i < 16; i++) snprintf(out + 2 * i, cap - 2 * (size_t)i, "%02x", d[i]);
        return 0;
    }
    if (kind == P2S_BAN_IP) {
        uint32_t ip, mask;
        if (parse_ip(in, &ip, &mask) != 0) return -1;
        int bits = 0;
        while (bits < 32 && (mask << bits) & 0x80000000u) bits++;
        if (bits == 32) snprintf(out, cap, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
        else snprintf(out, cap, "%u.%u.%u.%u/%d", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, bits);
        return 0;
    }
    return -1;
}

static int ban_covers(const p2s_ban_entry *b, const session *x) {
    if (b->kind == P2S_BAN_ACCOUNT) {
        char low[PO_ACCOUNT_MAX + 1];
        size_t n = 0;
        for (; x->account[n] && n < PO_ACCOUNT_MAX; n++) low[n] = (char)tolower((unsigned char)x->account[n]);
        low[n] = '\0';
        return n && !strcmp(low, b->target);
    }
    if (b->kind == P2S_BAN_DEVICE) {
        uint8_t d[16];
        return parse_device(b->target, d) == 0 && !memcmp(d, x->install, 16);
    }
    uint32_t ip, mask;
    const uint32_t have = session_ipv4(x);
    return have && parse_ip(b->target, &ip, &mask) == 0 && (have & mask) == ip;
}

static int ban_live(const p2s_ban_entry *b, uint64_t now) { return !b->expires_ms || b->expires_ms > now; }

static const char *kind_name(int kind) { return kind == P2S_BAN_DEVICE ? "device" : kind == P2S_BAN_ACCOUNT ? "account" : "ip"; }

static void bans_save(p2s_server *s) {
    char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
    data_path(s, "bans.txt", path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { admin_make_data_dir(s); f = fopen(tmp, "wb"); }
    if (!f) { slog(s, 1, "the bans cannot be saved to %s (%s)", path, strerror(errno)); return; }
    fprintf(f, "# InfinityPlus1 server bans (docs/server-admin.md). The server rewrites this file; edit it only while\n"
               "# the server is stopped, or use /reload after. One ban per line, fields separated by tabs:\n"
               "# number, device, ip or account, target, banned at (ms since 1970), ends at (ms, 0: permanent), by, name, reason\n");
    for (int i = 0; i < s->nbans; i++) {
        const p2s_ban_entry *b = &s->bans[i];
        fprintf(f, "%u\t%s\t%s\t%llu\t%llu\t%s\t%s\t%s\n", b->id, kind_name(b->kind), b->target,
                (unsigned long long)b->created_ms, (unsigned long long)b->expires_ms, b->by, b->name, b->reason);
    }
    const int bad = ferror(f);
    fclose(f);
    if (bad) { slog(s, 1, "the bans could not be written to %s", tmp); remove(tmp); return; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        slog(s, 1, "the bans could not be saved to %s (error %lu)", path, (unsigned long)GetLastError());
        remove(tmp);
    }
#else
    if (rename(tmp, path) != 0) { slog(s, 1, "the bans could not be saved to %s (%s)", path, strerror(errno)); remove(tmp); }
#endif
}

static p2s_ban_entry *bans_push(p2s_server *s) {
    if (s->nbans == s->bans_cap) {
        const int cap = s->bans_cap ? s->bans_cap * 2 : 32;
        p2s_ban_entry *n = (p2s_ban_entry *)realloc(s->bans, (size_t)cap * sizeof *n);
        if (!n) return NULL;
        s->bans = n;
        s->bans_cap = cap;
    }
    p2s_ban_entry *b = &s->bans[s->nbans++];
    memset(b, 0, sizeof *b);
    return b;
}

/* Read bans.txt over the list in memory. A broken line is skipped with a warning; never fatal. */
static int bans_load(p2s_server *s) {
    s->nbans = 0;
    char path[P2S_PATH_MAX + 32];
    data_path(s, "bans.txt", path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char line[1200];
    int ln = 0, bad = 0, expired = 0;
    const uint64_t now = p2s_now_ms();
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *l = line;
        if (ln == 1 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) l += 3;
        char *nl = strpbrk(l, "\r\n");
        if (nl) *nl = '\0';
        if (!*l || *l == '#') continue;
        char *fl[8];
        int n = 0;
        fl[n++] = l;
        for (char *p = l; *p && n < 8; p++)
            if (*p == '\t') { *p = '\0'; fl[n++] = p + 1; }
        p2s_ban_entry b;
        memset(&b, 0, sizeof b);
        b.id = (uint32_t)strtoul(fl[0], NULL, 10);
        b.kind = n >= 3 && !strcmp(fl[1], "device") ? P2S_BAN_DEVICE : n >= 3 && !strcmp(fl[1], "ip") ? P2S_BAN_IP
               : n >= 3 && !strcmp(fl[1], "account") ? P2S_BAN_ACCOUNT : 0;
        if (n < 5 || !b.id || !b.kind || normalize_target(b.kind, fl[2], b.target, sizeof b.target) != 0) {
            slog(s, 1, "%s line %d: not a ban (skipped)", path, ln);
            bad++;
            continue;
        }
        b.created_ms = strtoull(fl[3], NULL, 10);
        b.expires_ms = strtoull(fl[4], NULL, 10);
        if (n > 5) field(b.by, sizeof b.by, fl[5]);
        if (n > 6) field(b.name, sizeof b.name, fl[6]);
        if (n > 7) field(b.reason, sizeof b.reason, fl[7]);
        if (!ban_live(&b, now)) { expired++; continue; }
        p2s_ban_entry *d = bans_push(s);
        if (!d) break;
        *d = b;
        if (b.id >= s->next_ban) s->next_ban = b.id + 1;
    }
    fclose(f);
    s->next_ban_check = 0;   /* look at the ends of bans again */
    if (s->nbans || bad || expired)
        slog(s, 0, "bans: %d in force from %s%s%s", s->nbans, path, bad ? " (some lines skipped)" : "",
             expired ? " (some had ended)" : "");
    if (expired) bans_save(s);
    return 0;
}

static void mutes_load(p2s_server *s);
static void mutes_housekeeping(p2s_server *s, uint64_t now);

int admin_init(p2s_server *s) {
    s->next_ban = 1;
    char path[P2S_PATH_MAX + 32], old[P2S_PATH_MAX + 40];
    data_path(s, "audit.log", path, sizeof path);
    struct stat st;
    if (stat(path, &st) == 0 && (long long)st.st_size > AUDIT_ROTATE) {
        snprintf(old, sizeof old, "%s/audit.old.log", s->cfg.data_dir[0] ? s->cfg.data_dir : ".");
        remove(old);
        rename(path, old);
    }
    mutes_load(s);
    return bans_load(s);
}

void admin_free(p2s_server *s) {
    free(s->bans);
    s->bans = NULL;
    s->nbans = s->bans_cap = 0;
    free(s->mutes);
    s->mutes = NULL;
    s->nmutes = s->mutes_cap = 0;
}

static void ban_text(const p2s_ban_entry *b, uint64_t now, char *text, size_t cap) {
    char left[40] = "", reason[160] = "";
    if (b->expires_ms) span_text(b->expires_ms - now, left, sizeof left);
    ascii_line(b->reason, reason, sizeof reason);
    snprintf(text, cap, "You are banned from this server%s%s%s.%s%s", left[0] ? " (for another " : "", left,
             left[0] ? ")" : "", reason[0] ? " Reason: " : "", reason);
}

int admin_banned(p2s_server *s, const session *x, char *text, size_t cap) {
    const uint64_t now = p2s_now_ms();
    for (int i = 0; i < s->nbans; i++)
        if (ban_live(&s->bans[i], now) && ban_covers(&s->bans[i], x)) {
            ban_text(&s->bans[i], now, text, cap);
            return 1;
        }
    return 0;
}

/* Disconnect everyone online that a ban covers; returns how many. */
static int enforce(p2s_server *s, const p2s_ban_entry *b) {
    int n = 0;
    char text[PO_TEXT_MAX + 1];
    const uint64_t now = p2s_now_ms();
    for (int i = 0; i < s->nsessions; i++) {
        session *x = &s->sessions[i];
        if (x->state != S_READY || !ban_covers(b, x)) continue;
        ban_text(b, now, text, sizeof text);
        slog(s, 0, "%s is banned (ban %u): disconnected", who(x), b->id);
        session_drop(s, x, PO_E_BANNED, text, PO_CAUSE_KICK, "banned");
        n++;
    }
    return n;
}

void admin_housekeeping(p2s_server *s, uint64_t now) {
    mutes_housekeeping(s, now);
    if (now < s->next_ban_check) return;
    uint64_t next = now + 60000;   /* the next check: the earliest end of a ban, at most a minute away */
    int changed = 0;
    for (int i = 0; i < s->nbans;) {
        if (ban_live(&s->bans[i], now)) {
            if (s->bans[i].expires_ms && s->bans[i].expires_ms < next) next = s->bans[i].expires_ms;
            i++;
            continue;
        }
        char what[140];
        snprintf(what, sizeof what, "ban %u", s->bans[i].id);
        char target[100];
        snprintf(target, sizeof target, "%s %s", kind_name(s->bans[i].kind), s->bans[i].target);
        admin_audit(s, "server", "ban ended", target, 1, what);
        memmove(&s->bans[i], &s->bans[i + 1], (size_t)(s->nbans - i - 1) * sizeof *s->bans);
        s->nbans--;
        changed = 1;
    }
    s->next_ban_check = next;
    if (changed) bans_save(s);
}

static int ban_add(p2s_server *s, const char *by, int kind, const char *target, const char *name, uint32_t seconds,
                   const char *reason, char *out, size_t cap) {
    char norm[64], aud[100], why[200];
    snprintf(aud, sizeof aud, "%s %s", kind == P2S_BAN_DEVICE ? "device" : kind == P2S_BAN_IP ? "ip" : kind == P2S_BAN_ACCOUNT ? "account" : "?",
             target ? target : "");
    if ((kind != P2S_BAN_DEVICE && kind != P2S_BAN_IP && kind != P2S_BAN_ACCOUNT) || !target || normalize_target(kind, target, norm, sizeof norm) != 0) {
        say(out, cap, kind == P2S_BAN_ACCOUNT ? "\"%s\" is not an account name (3-16 letters, digits, - and _)." : kind == P2S_BAN_DEVICE ? "\"%s\" is not a device id (32 hex digits, as /players shows them)."
                                              : "\"%s\" is not an IPv4 address (a.b.c.d, or a.b.c.d/bits for a network).",
            target ? target : "");
        admin_audit(s, by, "ban", aud, 0, "not a valid target");
        return -1;
    }
    snprintf(aud, sizeof aud, "%s %s", kind_name(kind), norm);
    const uint64_t now = p2s_now_ms();
    p2s_ban_entry *b = NULL;
    int updated = 0;
    for (int i = 0; i < s->nbans && !b; i++)
        if (s->bans[i].kind == kind && !strcmp(s->bans[i].target, norm)) { b = &s->bans[i]; updated = 1; }
    if (!b) {
        b = bans_push(s);
        if (!b) { say(out, cap, "Out of memory."); admin_audit(s, by, "ban", aud, 0, "out of memory"); return -1; }
        b->id = s->next_ban++;
        b->kind = kind;
        snprintf(b->target, sizeof b->target, "%s", norm);
    }
    b->created_ms = now;
    b->expires_ms = seconds ? now + (uint64_t)seconds * 1000u : 0;
    field(b->by, sizeof b->by, by && *by ? by : "?");
    if (name && *name) field(b->name, sizeof b->name, name);
    field(b->reason, sizeof b->reason, reason ? reason : "");
    s->next_ban_check = 0;   /* look at the ends of bans again */
    bans_save(s);
    char len[40] = "for good";
    if (seconds) { char t[32]; span_text((uint64_t)seconds * 1000u, t, sizeof t); snprintf(len, sizeof len, "for %s", t); }
    const p2s_ban_entry copy = *b;
    const int dropped = enforce(s, &copy);
    say(out, cap, "Ban %u%s: %s %s%s%s, %s; %d player%s disconnected.%s%s", copy.id, updated ? " (updated)" : "",
        kind_name(kind), norm, copy.name[0] ? " - " : "", copy.name, len, dropped, dropped == 1 ? "" : "s",
        copy.reason[0] ? " Reason: " : "", copy.reason);
    snprintf(why, sizeof why, "ban %u, %s%s%s%s%s", copy.id, len, copy.name[0] ? ", player " : "", copy.name,
             copy.reason[0] ? ": " : "", copy.reason);
    admin_audit(s, by, "ban", aud, 1, why);
    return 0;
}

int p2s_ban(p2s_server *s, const char *by, int kind, const char *target, uint32_t seconds, const char *reason, char *out,
            size_t cap) {
    return ban_add(s, by, kind, target, NULL, seconds, reason, out, cap);
}

int p2s_ban_player(p2s_server *s, const char *by, uint32_t sid, int kind, uint32_t seconds, const char *reason, char *out,
                   size_t cap) {
    session *x = by_sid(s, sid);
    if (!x) {
        char t[32];
        snprintf(t, sizeof t, "session %u", sid);
        say(out, cap, "No player with session %u (/players lists them).", sid);
        admin_audit(s, by, "ban", t, 0, "no such session");
        return -1;
    }
    char target[64], name[40];
    if (kind == P2S_BAN_IP) {
        const uint32_t ip = session_ipv4(x);
        snprintf(target, sizeof target, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    } else if (kind == P2S_BAN_ACCOUNT) {
        if (!x->account[0]) kind = P2S_BAN_DEVICE;   /* a guest: their PC */
        else snprintf(target, sizeof target, "%s", x->account);
    }
    if (kind == P2S_BAN_DEVICE)
        for (int k = 0; k < 16; k++) snprintf(target + 2 * k, sizeof target - 2 * (size_t)k, "%02x", x->install[k]);
    snprintf(name, sizeof name, "%s", x->name[0] ? x->name : x->online_id);
    return ban_add(s, by, kind, target, name, seconds, reason, out, cap);
}

int p2s_unban(p2s_server *s, const char *by, uint32_t id, char *out, size_t cap) {
    char t[32];
    snprintf(t, sizeof t, "ban %u", id);
    for (int i = 0; i < s->nbans; i++) {
        if (s->bans[i].id != id) continue;
        char what[160];
        snprintf(what, sizeof what, "%s %s%s%s", kind_name(s->bans[i].kind), s->bans[i].target,
                 s->bans[i].name[0] ? " - " : "", s->bans[i].name);
        memmove(&s->bans[i], &s->bans[i + 1], (size_t)(s->nbans - i - 1) * sizeof *s->bans);
        s->nbans--;
        bans_save(s);
        say(out, cap, "Ban %u lifted (%s).", id, what);
        admin_audit(s, by, "unban", t, 1, what);
        return 0;
    }
    say(out, cap, "There is no ban %u (/bans lists them).", id);
    admin_audit(s, by, "unban", t, 0, "no such ban");
    return -1;
}

int p2s_bans(p2s_server *s, p2s_ban_entry *out, int max) {
    const uint64_t now = p2s_now_ms();
    int n = 0;
    for (int i = 0; i < s->nbans; i++) {
        if (!ban_live(&s->bans[i], now)) continue;
        if (out && n < max) out[n] = s->bans[i];
        n++;
    }
    return n;
}

/* ---- Bans by account (accounts.c) ------------------------------------------------------------ */

static void lower_name(const char *in, char *out, size_t cap) {
    size_t n = 0;
    for (; in && in[n] && n + 1 < cap; n++) out[n] = (char)tolower((unsigned char)in[n]);
    out[n] = '\0';
}

int admin_account_ban_of(p2s_server *s, const char *account, uint32_t *id, uint64_t *expires) {
    char low[PO_ACCOUNT_MAX + 1];
    lower_name(account, low, sizeof low);
    const uint64_t now = p2s_now_ms();
    *id = 0;
    *expires = 0;
    for (int i = 0; i < s->nbans; i++)
        if (s->bans[i].kind == P2S_BAN_ACCOUNT && ban_live(&s->bans[i], now) && !strcmp(s->bans[i].target, low)) {
            *id = s->bans[i].id;
            *expires = s->bans[i].expires_ms;
            return 1;
        }
    return 0;
}

int admin_account_banned(p2s_server *s, const char *account, char *text, size_t cap) {
    char low[PO_ACCOUNT_MAX + 1];
    lower_name(account, low, sizeof low);
    const uint64_t now = p2s_now_ms();
    for (int i = 0; i < s->nbans; i++)
        if (s->bans[i].kind == P2S_BAN_ACCOUNT && ban_live(&s->bans[i], now) && !strcmp(s->bans[i].target, low)) {
            char t[PO_TEXT_MAX + 1];
            ban_text(&s->bans[i], now, t, sizeof t);
            /* "You are banned ..." -> "This account is banned ..." */
            snprintf(text, cap, "This account is banned%s", t + strlen("You are banned"));
            return 1;
        }
    return 0;
}

int admin_ban_account(p2s_server *s, const char *by, const char *account, uint32_t seconds, const char *reason, char *out,
                      size_t cap) {
    if (po_account_name_ok(account) && !accounts_exists(s, account)) {
        say(out, cap, "There is no account \"%s\" (/account list shows them).", account);
        char t[40];
        snprintf(t, sizeof t, "account %s", account);
        admin_audit(s, by, "ban", t, 0, "no such account");
        return -1;
    }
    return ban_add(s, by, P2S_BAN_ACCOUNT, account, account, seconds, reason, out, cap);
}

void admin_unban_account(p2s_server *s, const char *by, const char *account) {
    char low[PO_ACCOUNT_MAX + 1];
    lower_name(account, low, sizeof low);
    int changed = 0;
    for (int i = 0; i < s->nbans;) {
        if (s->bans[i].kind != P2S_BAN_ACCOUNT || strcmp(s->bans[i].target, low)) { i++; continue; }
        char t[32];
        snprintf(t, sizeof t, "ban %u", s->bans[i].id);
        admin_audit(s, by, "unban", t, 1, "the account was removed");
        memmove(&s->bans[i], &s->bans[i + 1], (size_t)(s->nbans - i - 1) * sizeof *s->bans);
        s->nbans--;
        changed = 1;
    }
    if (changed) bans_save(s);
}

void admin_ip_only(const session *x, char *out, size_t cap) {
    const uint32_t ip = session_ipv4(x);
    snprintf(out, cap, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
}

void admin_span(uint64_t ms, char *out, size_t cap) { span_text(ms, out, cap); }

/* ---- Kick, announce, reload, stop -------------------------------------------------------- */

int p2s_kick(p2s_server *s, const char *by, uint32_t sid, const char *reason, char *out, size_t cap) {
    char t[64];
    snprintf(t, sizeof t, "session %u", sid);
    session *x = by_sid(s, sid);
    if (!x) {
        say(out, cap, "No player with session %u (/players lists them).", sid);
        admin_audit(s, by, "kick", t, 0, "no such session");
        return -1;
    }
    snprintf(t, sizeof t, "session %u (%s)", sid, x->name[0] ? x->name : x->online_id);
    char r[160], text[PO_TEXT_MAX + 1];
    ascii_line(reason, r, sizeof r);
    snprintf(text, sizeof text, "You were removed from the server%s%s", r[0] ? ": " : ".", r);
    slog(s, 0, "kicked %s%s%s", who(x), r[0] ? ": " : "", r);
    session_drop(s, x, PO_E_KICKED, text, PO_CAUSE_KICK, "kicked");
    say(out, cap, "Session %u kicked.", sid);
    admin_audit(s, by, "kick", t, 1, reason);
    return 0;
}

int p2s_announce(p2s_server *s, const char *by, const char *text, uint32_t rgb, char *out, size_t cap) {
    char ascii[P2S_ANNOUNCE_MAX + 1], cname[16];
    uint32_t ms;
    const int n = p2s_announce_preview(text, ascii, sizeof ascii, &ms);
    const char *cn = colour_name(rgb & 0xFFFFFFu, cname, sizeof cname);
    if (n <= 0 || n > P2S_ANNOUNCE_MAX) {
        if (n <= 0) say(out, cap, "Nothing to announce.");
        else say(out, cap, "Too long: %d characters as players see them, %d at most.", n, P2S_ANNOUNCE_MAX);
        admin_audit(s, by, "announce", cn, 0, n <= 0 ? "empty" : "too long");
        return -1;
    }
    uint8_t b[PO_ANNOUNCE_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ANNOUNCE);
    po_w_u8(&w, 0);                         /* flags: none yet */
    po_w_u32(&w, rgb & 0xFFFFFFu);
    po_w_u16(&w, ms);
    po_w_str(&w, ascii, PO_ANNOUNCE_MAX);
    int count = 0;
    if (!w.err && s->nready > 0) {
        session **to = (session **)malloc((size_t)s->nready * sizeof *to);
        if (to) {
            for (int i = 0; i < s->nsessions && count < s->nready; i++)
                if (s->sessions[i].state == S_READY) to[count++] = &s->sessions[i];
            send_many(s, to, count, PO_CH_CONTROL, w.p, w.len);
            free(to);
        }
    }
    say(out, cap, "Announced to %d player%s (%s, %u s): %s", count, count == 1 ? "" : "s", cn, (ms + 500) / 1000, ascii);
    char t[48];
    snprintf(t, sizeof t, "%d player%s, %s", count, count == 1 ? "" : "s", cn);
    admin_audit(s, by, "announce", t, 1, ascii);
    return 0;
}

int p2s_reload(p2s_server *s, const char *by, char *out, size_t cap) {
    content_check(s, 1);
    spawn_load_items(s);
    s->next_ban_check = 0;
    admin_housekeeping(s, p2s_now_ms());   /* bans that ended get their audit entry first */
    plugins_reload(s);
    bans_load(s);
    int dropped = 0;
    for (int i = 0; i < s->nbans; i++) {
        const p2s_ban_entry b = s->bans[i];
        dropped += enforce(s, &b);
    }
    say(out, cap, "The texts, items.txt, bans.txt and plugins_whitelist.txt were read again: %d item names; %d ban%s in force%s.", s->nitems, s->nbans,
        s->nbans == 1 ? "" : "s", dropped ? "; players they cover were disconnected" : "");
    char d[64];
    snprintf(d, sizeof d, "%d bans, %d players disconnected", s->nbans, dropped);
    admin_audit(s, by, "reload", "texts, bans", 1, d);
    return 0;
}

int p2s_request_stop(p2s_server *s, const char *by, const char *reason, char *out, size_t cap) {
    s->stop_requested = 1;
    say(out, cap, "The server is stopping.");
    admin_audit(s, by, "shutdown", "server", 1, reason);
    return 0;
}

int p2s_stop_requested(p2s_server *s) { return s->stop_requested; }

/* ---- The command line -------------------------------------------------------------------- */

/* What each role may type: the lowest role a command needs, and its line in /help. A moderator
 * has the player list, kick, ban and unban, announce and the audit log; an admin every command
 * but /reload, /shutdown and the accounts settings (accounts.c checks those and who manages
 * admins); the operator (console, window, the program's inbox) everything. */
static const struct { const char *name; int role; const char *help; } CMDS[] = {
    { "help", P2S_ROLE_PLAYER,      "  /help                                  this list" },
    { "status", P2S_ROLE_ADMIN,     "  /status                                players, rooms, traffic, bans" },
    { "players", P2S_ROLE_MODERATOR, "  /players                               who is online: session, name, account, device, address, ping, where" },
    { "kick", P2S_ROLE_MODERATOR,   "  /kick <session|name> [reason]          disconnect a player (they see the reason)" },
    { "ban", P2S_ROLE_MODERATOR,    "  /ban <session|name> [device|ip] [time] [reason]  ban that player: their account (a guest:\n"
                                    "                                         their device); \"device\" their PC, \"ip\" their address\n"
                                    "  /ban account <name> [time] [reason]    ban an account, online or not, on any PC\n"
                                    "  /ban device <id> [time] [reason]       ban a device id (32 hex digits, from /players)\n"
                                    "  /ban ip <a.b.c.d[/bits]> [time] [reason]  ban an address or network\n"
                                    "                                         time: 30m, 2h, 7d, a number of minutes, or perm (default)" },
    { "mute", P2S_ROLE_MODERATOR,   "  /mute <session|name> [minutes] [reason]  drop a player's chat and Simple Mail (default: until unmuted;\n"
                                    "                                         30m, 2h, 7d work too); they are told, nobody else" },
    { "unmute", P2S_ROLE_MODERATOR, "  /unmute <session|name|mute number>  lift a mute" },
    { "mutes", P2S_ROLE_MODERATOR,  "  /mutes                                 the mutes in force" },
    { "unban", P2S_ROLE_MODERATOR,  "  /unban <ban number>                    lift a ban" },
    { "bans", P2S_ROLE_MODERATOR,   "  /bans                                  the bans in force" },
    { "announce", P2S_ROLE_MODERATOR, "  /announce [#colour] <text>             a line every player sees at the top of the screen;\n"
                                    "                                         #white #yellow #orange #red #pink #purple #blue #cyan #green #grey or #RRGGBB" },
    { "rates", P2S_ROLE_ADMIN,      "  /rates [show]                          the rates: experience, drop, rare, meseta, type_points (1 = the game as made)\n"
                                    "  /rates set <name> <value> ...          change them for everyone now (0-100; all <value> sets the five)\n"
                                    "  /rates save | revert | default         keep the live rates for the next start; back to the saved ones; all 1" },
    { "drop", P2S_ROLE_ADMIN,       "  /drop <session|name> <item>            drop an item at a player's feet in a mission (its code or name)" },
    { "droptable", P2S_ROLE_ADMIN,  "  /droptable list|show|set|reset|save|revert  the drop tables, by area (/droptable help)" },
    { "gamedata", P2S_ROLE_ADMIN,   "  /gamedata [make|remake]                the game's data from the disc (items.txt, drop tables):\n                                         make: when it is missing; remake: make it again over it" },
    { "items", P2S_ROLE_ADMIN,      "  /items <search>                        item names and codes (from the game's disc: items.txt)" },
    { "plugins", P2S_ROLE_ADMIN,    "  /plugins [allow|refuse|whitelist]       the plugin setting; /plugins allow <SHA-256|seen number> [name], /plugins remove <SHA-256|name>:\n"
                                    "                                         the whitelist (/plugins shows it and the plugins seen at logins)" },
    { "account", P2S_ROLE_ADMIN,    "  /account ...                           accounts: list, create, password, role, remove (/account help)" },
    { "audit", P2S_ROLE_MODERATOR,  "  /audit [count] [search]                the latest admin operations, newest first" },
    { "reload", P2S_ROLE_OPERATOR,  "  /reload                                read the texts and bans.txt again" },
    { "shutdown", P2S_ROLE_OPERATOR, "  /shutdown [reason]                     stop the server (players are told)" },
};
#define NCMDS ((int)(sizeof CMDS / sizeof CMDS[0]))

static const char *next_word(const char *p, char *w, size_t cap) {
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t') {
        if (n + 1 < cap) w[n++] = *p;
        p++;
    }
    w[n] = '\0';
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static int word_is(const char *w, const char *name) {
    while (*w && *name && tolower((unsigned char)*w) == *name) { w++; name++; }
    return !*w && !*name;
}

/* The command's own name (aliases folded), or NULL when unknown. */
static const char *canonical(const char *w) {
    static const char *const ALIAS[][2] = { { "?", "help" }, { "who", "players" }, { "say", "announce" }, { "rate", "rates" },
                                            { "accounts", "account" }, { "plugin", "plugins" }, { "log", "audit" }, { "stop", "shutdown" }, { "quit", "shutdown" } };
    for (size_t i = 0; i < sizeof ALIAS / sizeof ALIAS[0]; i++) if (word_is(w, ALIAS[i][0])) return ALIAS[i][1];
    for (int i = 0; i < NCMDS; i++) if (word_is(w, CMDS[i].name)) return CMDS[i].name;
    return NULL;
}

static int needs(const char *cmd) {
    for (int i = 0; i < NCMDS; i++) if (!strcmp(CMDS[i].name, cmd)) return CMDS[i].role;
    return P2S_ROLE_OPERATOR;
}

static void help_for(int role, int brief, char *out, size_t cap) {
    if (brief) {
        say(out, cap, "Your commands (%s):", p2s_role_name(role));
        for (int i = 1; i < NCMDS; i++) if (CMDS[i].role <= role) add(out, cap, " /%s", CMDS[i].name);
        return;
    }
    say(out, cap, "Commands (the / is optional)%s%s%s:", role < P2S_ROLE_OPERATOR ? " for a" : "",
        role == P2S_ROLE_ADMIN ? "n " : role < P2S_ROLE_OPERATOR ? " " : "", role < P2S_ROLE_OPERATOR ? p2s_role_name(role) : "");
    for (int i = 0; i < NCMDS; i++) if (CMDS[i].role <= role) add(out, cap, "\n%s", CMDS[i].help);
}

/* "30m", "2h", "7d", "90" (minutes), "perm": seconds in *out (0: permanent); -1 when not a time. */
static int parse_time(const char *w, uint32_t *out) {
    if (word_is(w, "perm") || word_is(w, "permanent") || word_is(w, "forever")) { *out = 0; return 0; }
    char *end = NULL;
    const unsigned long v = strtoul(w, &end, 10);
    if (!end || end == w || (!isdigit((unsigned char)w[0]))) return -1;
    unsigned long mult;
    if (!*end || word_is(end, "m") || word_is(end, "min")) mult = 60;
    else if (word_is(end, "h")) mult = 3600;
    else if (word_is(end, "d")) mult = 86400;
    else if (word_is(end, "w")) mult = 7 * 86400;
    else return -1;
    if (v == 0) { *out = 0; return 0; }
    const unsigned long long sec = (unsigned long long)v * mult;
    *out = sec > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)sec;
    return 0;
}

static const char *class_name(int cls) {
    return cls == PO_CLASS_LOBBY ? "lobby room" : cls == PO_CLASS_PARTY ? "party room" : "room";
}

static int cmd_players(p2s_server *s, int brief, char *out, size_t cap) {
    const int n = s->nready;
    p2s_player *pl = n ? (p2s_player *)malloc((size_t)n * sizeof *pl) : NULL;
    const int got = pl ? p2s_players(s, pl, n) : 0;
    say(out, cap, "%d player%s online%s", got, got == 1 ? "" : "s", brief && got ? ":" : "");
    for (int i = 0; i < got && i < n; i++) {
        const p2s_player *p = &pl[i];
        if (brief) {
            if (i == 8) { add(out, cap, " and %d more", got - 8); break; }
            add(out, cap, "%s %u %s%s%s%s", i ? "," : "", p->session, p->online_id, p->account[0] ? " (" : "",
                p->account[0] ? (p->role ? p2s_role_name(p->role) : "account") : "", p->account[0] ? ")" : "");
            continue;
        }
        char where[48], on[32];
        if (p->room) snprintf(where, sizeof where, "%s %u", class_name(p->room_class), p->room);
        else snprintf(where, sizeof where, "not in a room");
        span_text(p->online_ms, on, sizeof on);
        add(out, cap, "\n  session %u  %s (online id %s)  account %s%s%s%s  %s (local %s)  ping %u ms  online %s  %s\n    device %s",
            p->session, p->name[0] ? p->name : p->online_id, p->online_id, p->account[0] ? p->account : "(guest)",
            p->role ? " (" : "", p->role ? p2s_role_name(p->role) : "", p->role ? ")" : "", p->ip, p->local_ip, p->ping_ms, on,
            where, p->device_hex);
    }
    free(pl);
    return 0;
}

static int cmd_bans(p2s_server *s, int brief, char *out, size_t cap) {
    const uint64_t now = p2s_now_ms();
    const int n = p2s_bans(s, NULL, 0);
    say(out, cap, "%d ban%s in force%s", n, n == 1 ? "" : "s", brief && n ? ":" : "");
    int shown = 0;
    for (int i = s->nbans - 1; i >= 0; i--) {   /* newest first */
        const p2s_ban_entry *b = &s->bans[i];
        if (!ban_live(b, now)) continue;
        char when[32], left[32] = "permanent";
        local_time(b->created_ms, when, sizeof when);
        if (b->expires_ms) { char t[24]; span_text(b->expires_ms - now, t, sizeof t); snprintf(left, sizeof left, "%s left", t); }
        if (brief) {
            if (shown++ == 5) { add(out, cap, " ..."); break; }
            add(out, cap, "%s %u %s %s (%s)", shown > 1 ? "," : "", b->id, kind_name(b->kind),
                b->kind == P2S_BAN_DEVICE && b->name[0] ? b->name : b->target, left);
            continue;
        }
        add(out, cap, "\n  ban %u  %s %s%s%s  %s  (by %s, %s)%s%s", b->id, kind_name(b->kind), b->target,
            b->name[0] ? " - " : "", b->name, left, b->by, when, b->reason[0] ? "  reason: " : "", b->reason);
    }
    return 0;
}

static int cmd_audit(p2s_server *s, int brief, const char *rest, char *out, size_t cap) {
    char w[32];
    int count = brief ? 3 : 20;
    const char *after = next_word(rest, w, sizeof w);
    if (w[0] && isdigit((unsigned char)w[0])) {
        count = atoi(w);
        if (count < 1) count = 1;
        if (count > (brief ? 5 : 500)) count = brief ? 5 : 500;
        rest = after;
    }
    p2s_audit_entry *e = (p2s_audit_entry *)malloc((size_t)count * sizeof *e);
    const int n = e ? p2s_audit(s, rest, e, count) : 0;
    if (n) say(out, cap, "The latest %d admin operation%s%s%s%s, newest first:", n, n == 1 ? "" : "s",
                rest[0] ? " matching \"" : "", rest, rest[0] ? "\"" : "");
    else say(out, cap, "No admin operations%s%s%s.", rest[0] ? " match \"" : " yet", rest, rest[0] ? "\"" : "");
    for (int i = 0; i < n; i++) {
        char when[32];
        local_time(e[i].ms, when, sizeof when);
        if (brief) add(out, cap, "%s %s %s %s %s%s", i ? ";" : "", when + 11, e[i].by, e[i].action, e[i].target, e[i].ok ? "" : " FAILED");
        else add(out, cap, "\n  %s  %s  %s %s%s%s%s", when, e[i].by, e[i].action, e[i].target, e[i].ok ? "" : "  FAILED",
                 e[i].detail[0] ? "  - " : "", e[i].detail);
    }
    free(e);
    return 0;
}

static int same_text(const char *a, const char *b) {
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return !*a && !*b;
}

/* A player online by session number or by name (online id, account, or the name asked for). */
static session *target_of(p2s_server *s, const char *w) {
    if (!w[0]) return NULL;
    char *end = NULL;
    const unsigned long sid = strtoul(w, &end, 10);
    if (isdigit((unsigned char)w[0]) && end && !*end) return by_sid(s, (uint32_t)sid);
    for (int i = 0; i < s->nsessions; i++) {
        session *x = &s->sessions[i];
        if (x->state == S_READY && (same_text(x->online_id, w) || (x->account[0] && same_text(x->account, w)))) return x;
    }
    for (int i = 0; i < s->nsessions; i++) {
        session *x = &s->sessions[i];
        if (x->state == S_READY && x->name[0] && same_text(x->name, w)) return x;
    }
    return NULL;
}

/* A moderator or admin acts only on players below their own role. 0 allowed, else -1 with why. */
static int outranks(p2s_server *s, int role, int target_role, const char *who_t, const char *by, const char *action, char *out, size_t cap) {
    if (role >= P2S_ROLE_OPERATOR || target_role < role) return 0;
    say(out, cap, "Not allowed: %s is a%s %s.", who_t, target_role == P2S_ROLE_ADMIN ? "n" : "", p2s_role_name(target_role));
    admin_audit(s, by, action, who_t, 0, "not allowed: the same role or higher");
    return -1;
}

static int cmd_kick(p2s_server *s, const char *by, int role, const char *rest, char *out, size_t cap) {
    char n[48];
    const char *reason = next_word(rest, n, sizeof n);
    if (!n[0]) { say(out, cap, "/kick <session or name> [reason]: /players lists them"); return 1; }
    session *x = target_of(s, n);
    if (!x) { say(out, cap, "No player \"%s\" online (/players lists them).", n); return 1; }
    if (outranks(s, role, x->role, x->online_id, by, "kick", out, cap)) return 1;
    return p2s_kick(s, by, x->sid, reason, out, cap) ? 1 : 0;
}

static int cmd_ban(p2s_server *s, const char *by, int role, const char *rest, char *out, size_t cap) {
    char w[80], target[80];
    const char *p = next_word(rest, w, sizeof w);
    int kind = 0;
    session *x = NULL;
    if (word_is(w, "device") || word_is(w, "ip") || word_is(w, "account")) {
        kind = word_is(w, "device") ? P2S_BAN_DEVICE : word_is(w, "ip") ? P2S_BAN_IP : P2S_BAN_ACCOUNT;
        p = next_word(p, target, sizeof target);
        if (!target[0]) {
            say(out, cap, "/ban %s <%s> [time] [reason]", w, kind == P2S_BAN_IP ? "a.b.c.d" : kind == P2S_BAN_ACCOUNT ? "account name" : "device id");
            return 1;
        }
        if (kind == P2S_BAN_ACCOUNT && outranks(s, role, accounts_role(s, target), target, by, "ban", out, cap)) return 1;
    } else {
        if (!w[0]) { say(out, cap, "/ban <session or name> [device|ip] [time] [reason], /ban account|device|ip <target> ... (/help)"); return 1; }
        x = target_of(s, w);
        if (!x) {
            if (accounts_exists(s, w)) {        /* an account not online */
                kind = P2S_BAN_ACCOUNT;
                snprintf(target, sizeof target, "%s", w);
                if (outranks(s, role, accounts_role(s, target), target, by, "ban", out, cap)) return 1;
            } else { say(out, cap, "No player \"%s\" online, and no account of that name (/players lists them).", w); return 1; }
        } else {
            if (outranks(s, role, x->role, x->online_id, by, "ban", out, cap)) return 1;
            kind = x->account[0] ? P2S_BAN_ACCOUNT : P2S_BAN_DEVICE;
            const char *q = next_word(p, w, sizeof w);
            if (word_is(w, "ip")) { kind = P2S_BAN_IP; p = q; }
            else if (word_is(w, "device")) { kind = P2S_BAN_DEVICE; p = q; }
            else if (word_is(w, "account")) p = q;
        }
    }
    uint32_t secs = 0;
    const char *q = next_word(p, w, sizeof w);
    if (w[0] && parse_time(w, &secs) == 0) p = q;
    if (x) return p2s_ban_player(s, by, x->sid, kind, secs, p, out, cap) ? 1 : 0;
    if (kind == P2S_BAN_ACCOUNT) return admin_ban_account(s, by, target, secs, p, out, cap) ? 1 : 0;
    return p2s_ban(s, by, kind, target, secs, p, out, cap) ? 1 : 0;
}

/* ---- Mutes (docs/server-admin.md "Mutes") ---------------------------------------------------
 * A mute follows the player's account when they have one, else their device (what a ban of a
 * guest follows). While muted, their room chat (the chat limit's recognition, plus the same line
 * the game sends wrapped to the room's host) and their Simple Mail are dropped; nothing else.
 * mutes.txt keeps them across restarts, written as bans.txt is. */

struct mute {
    uint32_t id;
    int kind;                  /* P2S_BAN_ACCOUNT or P2S_BAN_DEVICE */
    char target[64];           /* the account (lower case) or the device id (32 hex digits) */
    char name[33];             /* the player's name when muted */
    uint64_t created_ms, expires_ms;   /* expires 0: until unmuted */
    char by[32];
    char reason[128];
};

static void mute_key(const session *x, int *kind, char *target, size_t cap) {
    if (x->account[0]) {
        *kind = P2S_BAN_ACCOUNT;
        size_t n = 0;
        for (; x->account[n] && n + 1 < cap; n++) target[n] = (char)tolower((unsigned char)x->account[n]);
        target[n] = '\0';
    } else {
        *kind = P2S_BAN_DEVICE;
        for (int k = 0; k < 16; k++) snprintf(target + 2 * k, cap - 2 * (size_t)k, "%02x", x->install[k]);
    }
}

static int mute_live(const struct mute *m, uint64_t now) { return !m->expires_ms || m->expires_ms > now; }

static struct mute *mute_of(p2s_server *s, const session *x) {
    int kind;
    char t[64];
    mute_key(x, &kind, t, sizeof t);
    const uint64_t now = p2s_now_ms();
    for (int i = 0; i < s->nmutes; i++)
        if (s->mutes[i].kind == kind && !strcmp(s->mutes[i].target, t) && mute_live(&s->mutes[i], now)) return &s->mutes[i];
    return NULL;
}

static void mutes_save(p2s_server *s) {
    char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
    data_path(s, "mutes.txt", path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { admin_make_data_dir(s); f = fopen(tmp, "wb"); }
    if (!f) { slog(s, 1, "the mutes cannot be saved to %s (%s)", path, strerror(errno)); return; }
    fprintf(f, "# InfinityPlus1 server mutes (docs/server-admin.md). The server rewrites this file; edit it only while\n"
               "# the server is stopped. One mute per line, fields separated by tabs:\n"
               "# number, account or device, target, muted at (ms since 1970), ends at (ms, 0: until unmuted), by, name, reason\n");
    for (int i = 0; i < s->nmutes; i++) {
        const struct mute *m = &s->mutes[i];
        fprintf(f, "%u\t%s\t%s\t%llu\t%llu\t%s\t%s\t%s\n", m->id, kind_name(m->kind), m->target, (unsigned long long)m->created_ms,
                (unsigned long long)m->expires_ms, m->by, m->name, m->reason);
    }
    const int bad = ferror(f);
    fclose(f);
    if (bad) { slog(s, 1, "the mutes could not be written to %s", tmp); remove(tmp); return; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        slog(s, 1, "the mutes could not be saved to %s (error %lu)", path, (unsigned long)GetLastError());
        remove(tmp);
    }
#else
    if (rename(tmp, path) != 0) { slog(s, 1, "the mutes could not be saved to %s (%s)", path, strerror(errno)); remove(tmp); }
#endif
}

static struct mute *mutes_push(p2s_server *s) {
    if (s->nmutes == s->mutes_cap) {
        const int cap = s->mutes_cap ? s->mutes_cap * 2 : 32;
        struct mute *n = (struct mute *)realloc(s->mutes, (size_t)cap * sizeof *n);
        if (!n) return NULL;
        s->mutes = n;
        s->mutes_cap = cap;
    }
    struct mute *m = &s->mutes[s->nmutes++];
    memset(m, 0, sizeof *m);
    return m;
}

static void mutes_load(p2s_server *s) {
    s->nmutes = 0;
    if (!s->next_mute) s->next_mute = 1;
    char path[P2S_PATH_MAX + 32];
    data_path(s, "mutes.txt", path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[1200];
    int ln = 0, bad = 0, ended = 0;
    const uint64_t now = p2s_now_ms();
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *l = line;
        if (ln == 1 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) l += 3;
        l[strcspn(l, "\r\n")] = '\0';
        if (!*l || *l == '#') continue;
        char *fl[8];
        int n = 0;
        fl[n++] = l;
        for (char *p = l; *p && n < 8; p++)
            if (*p == '\t') { *p = '\0'; fl[n++] = p + 1; }
        struct mute m;
        memset(&m, 0, sizeof m);
        m.id = n >= 1 ? (uint32_t)strtoul(fl[0], NULL, 10) : 0;
        m.kind = n >= 3 && !strcmp(fl[1], "account") ? P2S_BAN_ACCOUNT : n >= 3 && !strcmp(fl[1], "device") ? P2S_BAN_DEVICE : 0;
        if (n < 5 || !m.id || !m.kind || normalize_target(m.kind, fl[2], m.target, sizeof m.target) != 0) {
            slog(s, 1, "%s line %d: not a mute (skipped)", path, ln);
            bad++;
            continue;
        }
        m.created_ms = strtoull(fl[3], NULL, 10);
        m.expires_ms = strtoull(fl[4], NULL, 10);
        if (n > 5) field(m.by, sizeof m.by, fl[5]);
        if (n > 6) field(m.name, sizeof m.name, fl[6]);
        if (n > 7) field(m.reason, sizeof m.reason, fl[7]);
        if (!mute_live(&m, now)) { ended++; continue; }
        struct mute *d = mutes_push(s);
        if (!d) break;
        *d = m;
        if (m.id >= s->next_mute) s->next_mute = m.id + 1;
    }
    fclose(f);
    s->next_mute_check = 0;
    if (s->nmutes || bad || ended)
        slog(s, 0, "mutes: %d in force from %s%s%s", s->nmutes, path, bad ? " (some lines skipped)" : "", ended ? " (some had ended)" : "");
    if (ended) mutes_save(s);
}

/* "(12 minutes left)" / "(until unmuted)" */
static void mute_left(const struct mute *m, uint64_t now, char *out, size_t cap) {
    if (!m->expires_ms) { snprintf(out, cap, "until unmuted"); return; }
    const uint64_t left = m->expires_ms > now ? m->expires_ms - now : 0;
    const uint64_t min = (left + 59999) / 60000;
    if (min < 120) snprintf(out, cap, "%llu minute%s left", (unsigned long long)min, min == 1 ? "" : "s");
    else { char t[32]; span_text(left, t, sizeof t); snprintf(out, cap, "%s left", t); }
}

static void mute_tell(p2s_server *s, session *x, const struct mute *m) {
    char left[48], text[PO_TEXT_MAX + 1], reason[160] = "";
    mute_left(m, p2s_now_ms(), left, sizeof left);
    ascii_line(m->reason, reason, sizeof reason);
    snprintf(text, sizeof text, "You are muted by a moderator (%s).%s%s", left, reason[0] ? " Reason: " : "", reason);
    send_notice(s, x, PO_E_MUTED, text);
}

/* Every session online that a mute covers (or covered, m NULL: the mute went) takes it now. */
static int mute_apply(p2s_server *s, int kind, const char *target, const struct mute *m, int tell) {
    int n = 0;
    for (int i = 0; i < s->nsessions; i++) {
        session *x = &s->sessions[i];
        if (x->state != S_READY) continue;
        int k;
        char t[64];
        mute_key(x, &k, t, sizeof t);
        if (k != kind || strcmp(t, target)) continue;
        x->muted_until = m ? (m->expires_ms ? m->expires_ms : UINT64_MAX) : 0;
        if (tell && m) mute_tell(s, x, m);
        else if (tell) send_notice(s, x, PO_E_MUTED, "You are no longer muted: you can chat again.");
        n++;
    }
    return n;
}

void admin_mute_login(p2s_server *s, session *x) {
    const struct mute *m = mute_of(s, x);
    x->muted_until = m ? (m->expires_ms ? m->expires_ms : UINT64_MAX) : 0;
    if (m) mute_tell(s, x, m);
}

int admin_muted(p2s_server *s, session *x) {
    if (!x->muted_until) return 0;
    if (x->muted_until != UINT64_MAX && x->muted_until <= p2s_now_ms()) return 0;   /* ended: housekeeping tidies up */
    (void)s;
    return 1;
}

/* A chat line: a room stream data segment whose game message is chat ("03 04" at its bytes 4-5),
 * or the same line wrapped for the room's host ("F0 04", the chat message at +36, its "03 04" at
 * +40) [seen in the chat session's logs: each line goes both ways, in a party]; in the lobby, a
 * room message (below). */
int admin_muted_chat(p2s_server *s, session *x, const uint8_t *d, size_t len) {
    if (!admin_muted(s, x)) return 0;
    /* A chat line in the lobby (a room message: its sender's RESULT still says ok, nothing shows)
       or in a party (a stream segment): guard_chat_kind tells which (guard.c). */
    uint32_t req = 0;
    const int kind = guard_chat_kind(d, len, &req);
    if (!kind) return 0;
    s->st.mute_dropped++;
    if (kind == 1 && req) send_result(s, x, req, PO_ROOM_MSG, PO_OK);
    return 1;
}

static void mutes_housekeeping(p2s_server *s, uint64_t now) {
    if (now < s->next_mute_check) return;
    uint64_t next = now + 60000;
    int changed = 0;
    for (int i = 0; i < s->nmutes;) {
        struct mute *m = &s->mutes[i];
        if (mute_live(m, now)) {
            if (m->expires_ms && m->expires_ms < next) next = m->expires_ms;
            i++;
            continue;
        }
        char what[40], target[100];
        snprintf(what, sizeof what, "mute %u", m->id);
        snprintf(target, sizeof target, "%s %s", kind_name(m->kind), m->target);
        admin_audit(s, "server", "mute ended", target, 1, what);
        const int kind = m->kind;
        char t[64];
        snprintf(t, sizeof t, "%s", m->target);
        memmove(&s->mutes[i], &s->mutes[i + 1], (size_t)(s->nmutes - i - 1) * sizeof *s->mutes);
        s->nmutes--;
        mute_apply(s, kind, t, NULL, 1);
        changed = 1;
    }
    s->next_mute_check = next;
    if (changed) mutes_save(s);
}

static int cmd_mute(p2s_server *s, const char *by, int role, const char *rest, char *out, size_t cap) {
    char w[80];
    const char *p = next_word(rest, w, sizeof w);
    if (!w[0]) { say(out, cap, "/mute <session or name> [minutes] [reason]"); return 1; }
    session *x = target_of(s, w);
    int kind;
    char target[64], name[40] = "", aud[100];
    if (x) {
        if (outranks(s, role, x->role, x->online_id, by, "mute", out, cap)) return 1;
        mute_key(x, &kind, target, sizeof target);
        snprintf(name, sizeof name, "%s", x->online_id);
    } else if (accounts_exists(s, w)) {                        /* an account not online */
        if (outranks(s, role, accounts_role(s, w), w, by, "mute", out, cap)) return 1;
        kind = P2S_BAN_ACCOUNT;
        normalize_target(kind, w, target, sizeof target);
        snprintf(name, sizeof name, "%s", w);
    } else { say(out, cap, "No player \"%s\" online, and no account of that name (/players lists them).", w); return 1; }
    uint32_t secs = 0;
    const char *q = next_word(p, w, sizeof w);
    if (w[0] && parse_time(w, &secs) == 0) p = q;
    snprintf(aud, sizeof aud, "%s %s", kind_name(kind), target);
    const uint64_t now = p2s_now_ms();
    struct mute *m = NULL;
    int updated = 0;
    for (int i = 0; i < s->nmutes && !m; i++)
        if (s->mutes[i].kind == kind && !strcmp(s->mutes[i].target, target)) { m = &s->mutes[i]; updated = 1; }
    if (!m) {
        m = mutes_push(s);
        if (!m) { say(out, cap, "Out of memory."); admin_audit(s, by, "mute", aud, 0, "out of memory"); return 1; }
        m->id = s->next_mute++;
        m->kind = kind;
        snprintf(m->target, sizeof m->target, "%s", target);
    }
    m->created_ms = now;
    m->expires_ms = secs ? now + (uint64_t)secs * 1000u : 0;
    field(m->by, sizeof m->by, by && *by ? by : "?");
    field(m->name, sizeof m->name, name);
    field(m->reason, sizeof m->reason, p);
    s->next_mute_check = 0;
    mutes_save(s);
    const struct mute copy = *m;
    const int online = mute_apply(s, kind, target, &copy, 1);
    char len[48];
    mute_left(&copy, now, len, sizeof len);
    say(out, cap, "Mute %u%s: %s (%s %s), %s%s.%s%s", copy.id, updated ? " (updated)" : "", copy.name, kind_name(kind), target, len,
        online ? "" : "; not online now", copy.reason[0] ? " Reason: " : "", copy.reason);
    char why[200];
    snprintf(why, sizeof why, "mute %u, %s, player %s%s%s", copy.id, len, copy.name, copy.reason[0] ? ": " : "", copy.reason);
    admin_audit(s, by, "mute", aud, 1, why);
    return 0;
}

static int cmd_unmute(p2s_server *s, const char *by, int role, const char *rest, char *out, size_t cap) {
    char w[80];
    next_word(rest, w, sizeof w);
    if (!w[0]) { say(out, cap, "/unmute <session, name or mute number> (/mutes lists them)"); return 1; }
    int at = -1;
    session *x = target_of(s, w);
    if (x) {
        int kind;
        char t[64];
        mute_key(x, &kind, t, sizeof t);
        for (int i = 0; i < s->nmutes && at < 0; i++) if (s->mutes[i].kind == kind && !strcmp(s->mutes[i].target, t)) at = i;
    }
    for (int i = 0; i < s->nmutes && at < 0; i++)
        if (same_text(s->mutes[i].name, w) || same_text(s->mutes[i].target, w)) at = i;
    if (at < 0 && isdigit((unsigned char)w[0])) {
        const uint32_t id = (uint32_t)strtoul(w, NULL, 10);
        for (int i = 0; i < s->nmutes && at < 0; i++) if (s->mutes[i].id == id) at = i;
    }
    if (at < 0) {
        say(out, cap, "\"%s\" is not muted (/mutes lists the mutes).", w);
        admin_audit(s, by, "unmute", w, 0, "not muted");
        return 1;
    }
    const struct mute m = s->mutes[at];
    if (m.kind == P2S_BAN_ACCOUNT && outranks(s, role, accounts_role(s, m.target), m.target, by, "unmute", out, cap)) return 1;
    if (x && x->state == S_READY && outranks(s, role, x->role, x->online_id, by, "unmute", out, cap)) return 1;
    memmove(&s->mutes[at], &s->mutes[at + 1], (size_t)(s->nmutes - at - 1) * sizeof *s->mutes);
    s->nmutes--;
    mutes_save(s);
    mute_apply(s, m.kind, m.target, NULL, 1);
    char t[100], what[80];
    snprintf(t, sizeof t, "%s %s", kind_name(m.kind), m.target);
    snprintf(what, sizeof what, "mute %u, player %s", m.id, m.name);
    say(out, cap, "Mute %u lifted: %s can chat again.", m.id, m.name[0] ? m.name : m.target);
    admin_audit(s, by, "unmute", t, 1, what);
    return 0;
}

static int cmd_mutes(p2s_server *s, int brief, char *out, size_t cap) {
    const uint64_t now = p2s_now_ms();
    int n = 0;
    for (int i = 0; i < s->nmutes; i++) n += mute_live(&s->mutes[i], now);
    say(out, cap, "%d mute%s in force%s", n, n == 1 ? "" : "s", brief && n ? ":" : "");
    int shown = 0;
    for (int i = s->nmutes - 1; i >= 0; i--) {
        const struct mute *m = &s->mutes[i];
        if (!mute_live(m, now)) continue;
        char left[48];
        mute_left(m, now, left, sizeof left);
        if (brief) {
            if (shown++ == 5) { add(out, cap, " ..."); break; }
            add(out, cap, "%s %u %s (%s)", shown > 1 ? "," : "", m->id, m->name[0] ? m->name : m->target, left);
            continue;
        }
        char when[32];
        local_time(m->created_ms, when, sizeof when);
        add(out, cap, "\n  mute %u  %s %s%s%s  %s  (by %s, %s)%s%s", m->id, kind_name(m->kind), m->target, m->name[0] ? " - " : "",
            m->name, left, m->by, when, m->reason[0] ? "  reason: " : "", m->reason);
    }
    return 0;
}

int admin_command_role(p2s_server *s, const char *by, int role, int brief, const char *line, char *out, size_t cap) {
    if (out && cap) out[0] = '\0';
    char w[32], whole[1024], args[1024];
    /* One line: whatever follows a line break is not part of it; trailing blanks go. */
    snprintf(whole, sizeof whole, "%s", line ? line : "");
    whole[strcspn(whole, "\r\n")] = '\0';
    for (size_t n = strlen(whole); n && (whole[n - 1] == ' ' || whole[n - 1] == '\t'); n--) whole[n - 1] = '\0';
    const char *p = whole;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '/') p++;
    snprintf(args, sizeof args, "%s", next_word(p, w, sizeof w));
    const char *cmd = w[0] ? canonical(w) : "help";
    if (!cmd) { say(out, cap, "Unknown command \"%s\": /help lists them.", w); return 1; }
    if (needs(cmd) > role) {
        say(out, cap, "Not allowed: /%s is not a%s %s's command (/help lists yours).", cmd, role == P2S_ROLE_ADMIN || role == P2S_ROLE_OPERATOR ? "n" : "", p2s_role_name(role));
        return 1;
    }
    if (!strcmp(cmd, "help")) { help_for(role, brief, out, cap); return 0; }
    if (!strcmp(cmd, "status")) {
        p2s_status st;
        p2s_get_status(s, &st);
        char up[32];
        span_text(st.now_ms - st.started_ms, up, sizeof up);
        say(out, cap, "\"%s\", up %s: %d of %d players, %d connections; rooms: %d lobby, %d party, %d other; "
                      "messages %llu in, %llu out; dropped %llu bad, %llu early, %llu spoofed, "
                      "%llu out of scope; %llu refused; protection: %llu connections refused, %llu messages "
                      "over the limit, %llu flooders dropped, %llu cool-downs, %llu chat lines dropped; "
                      "accounts: %llu logins, %llu wrong passwords, %llu refused by the limits, %llu sign-ups; "
                      "%d bans; memory %.1f MB",
            s->cfg.server_name, up, st.players, st.max_players, st.connections, st.rooms[0], st.rooms[1], st.rooms[2],
            (unsigned long long)st.msgs_in, (unsigned long long)st.msgs_out,
            (unsigned long long)st.dropped_bad, (unsigned long long)st.dropped_early, (unsigned long long)st.dropped_spoof,
            (unsigned long long)st.dropped_scope, (unsigned long long)st.refused,
            (unsigned long long)st.refused_limit, (unsigned long long)st.limited, (unsigned long long)st.flood_kicks,
            (unsigned long long)st.cooldowns, (unsigned long long)st.chat_dropped, (unsigned long long)st.logins,
            (unsigned long long)st.login_fails, (unsigned long long)st.login_limited, (unsigned long long)st.signups,
            p2s_bans(s, NULL, 0), (double)st.mem_bytes / 1048576.0);
        return 0;
    }
    if (!strcmp(cmd, "players")) return cmd_players(s, brief, out, cap);
    if (!strcmp(cmd, "kick")) return cmd_kick(s, by, role, args, out, cap);
    if (!strcmp(cmd, "mute")) return cmd_mute(s, by, role, args, out, cap);
    if (!strcmp(cmd, "unmute")) return cmd_unmute(s, by, role, args, out, cap);
    if (!strcmp(cmd, "mutes")) return cmd_mutes(s, brief, out, cap);
    if (!strcmp(cmd, "ban")) return cmd_ban(s, by, role, args, out, cap);
    if (!strcmp(cmd, "unban")) {
        char n[32];
        next_word(args, n, sizeof n);
        char *end = NULL;
        const unsigned long id = strtoul(n, &end, 10);
        if (!n[0] || !end || *end) { say(out, cap, "/unban <ban number>: /bans lists them"); return 1; }
        if (role < P2S_ROLE_OPERATOR)
            for (int i = 0; i < s->nbans; i++)
                if (s->bans[i].id == (uint32_t)id && s->bans[i].kind == P2S_BAN_ACCOUNT) {
                    if (outranks(s, role, accounts_role(s, s->bans[i].target), s->bans[i].target, by, "unban", out, cap)) return 1;
                }
        return p2s_unban(s, by, (uint32_t)id, out, cap) ? 1 : 0;
    }
    if (!strcmp(cmd, "bans")) return cmd_bans(s, brief, out, cap);
    if (!strcmp(cmd, "announce")) {
        uint32_t rgb = P2S_ANNOUNCE_COLOUR;
        const char *text = args;
        if (args[0] == '#') {
            char c[16];
            const char *after = next_word(args, c, sizeof c);
            if (p2s_colour(c, &rgb) != 0) {
                say(out, cap, "\"%s\" is not a colour: #white #yellow #orange #red #pink #purple #blue #cyan #green #grey or #RRGGBB", c);
                return 1;
            }
            text = after;
        }
        if (!*text) { say(out, cap, "/announce [#colour] <text>"); return 1; }
        return p2s_announce(s, by, text, rgb, out, cap) ? 1 : 0;
    }
    if (!strcmp(cmd, "rates")) return rates_command(s, by, args, out, cap);
    if (!strcmp(cmd, "items")) return spawn_items_command(s, brief, args, out, cap);
    if (!strcmp(cmd, "gamedata")) {
        const char *ga = args;
        while (*ga == ' ') ga++;
        if (!strcmp(ga, "make") || !strcmp(ga, "remake")) return p2s_gamedata_make(s, by, ga[0] == 'r', out, cap) == 1 ? 0 : 1;
        if (*ga) { say(out, cap, "/gamedata [make|remake]"); return 1; }
        say(out, cap, "Game data: %d of 4 files (items.txt, droptables_game.bin, enemies.txt, areas.txt); disc: %s.%s%s%s /gamedata make (or remake) makes them from it.",
            p2s_gamedata_have(s), s->cfg.disc[0] ? s->cfg.disc : "none found", s->gd ? " Being made now." : "",
            s->gd_msg[0] && !s->gd ? " Last: " : "", s->gd_msg[0] && !s->gd ? s->gd_msg : "");
        return 0;
    }
    if (!strcmp(cmd, "droptable") || !strcmp(cmd, "droptables")) return droptables_command(s, by, brief, args, out, cap);
    if (!strcmp(cmd, "drop")) {
        char n[48];
        const char *code = next_word(args, n, sizeof n);
        if (!n[0] || !*code) { say(out, cap, "/drop <session or name> <item code or name>: /players lists them"); return 1; }
        session *x = target_of(s, n);
        if (!x) { say(out, cap, "No player \"%s\" online (/players lists them).", n); return 1; }
        return spawn_command(s, by, x, code, out, cap);
    }
    if (!strcmp(cmd, "plugins")) return plugins_command(s, by, brief, args, out, cap);
    if (!strcmp(cmd, "account")) {
        /* the password is the rest of the line as typed: take it from the line itself, not args */
        const char *raw = p;
        while (*raw && *raw != ' ' && *raw != '\t') raw++;
        if (*raw) raw++;
        return accounts_command(s, by, role, brief, raw, out, cap);
    }
    if (!strcmp(cmd, "reload")) return p2s_reload(s, by, out, cap) ? 1 : 0;
    if (!strcmp(cmd, "audit")) return cmd_audit(s, brief, args, out, cap);
    if (!strcmp(cmd, "shutdown")) return p2s_request_stop(s, by, args, out, cap) ? 1 : 0;
    say(out, cap, "Unknown command \"%s\": /help lists them.", w);
    return 1;
}

int p2s_command(p2s_server *s, const char *by, const char *line, char *out, size_t cap) {
    return admin_command_role(s, by, P2S_ROLE_OPERATOR, 0, line, out, cap);
}

int p2s_command_as(p2s_server *s, const char *by, int role, const char *line, char *out, size_t cap) {
    if (role < P2S_ROLE_PLAYER) role = P2S_ROLE_PLAYER;
    if (role > P2S_ROLE_OPERATOR) role = P2S_ROLE_OPERATOR;
    return admin_command_role(s, by, role, 0, line, out, cap);
}

/* The role a command needs (the table above): the web panel's pages ask it, so their rules are the
 * chat commands'. A command not in the table: the operator's. */
int admin_command_need(const char *cmd) {
    for (size_t i = 0; i < sizeof CMDS / sizeof *CMDS; i++)
        if (!strcmp(CMDS[i].name, cmd)) return CMDS[i].role;
    return P2S_ROLE_OPERATOR;
}
