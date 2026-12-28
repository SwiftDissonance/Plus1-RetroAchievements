/* The server's plugin policy (docs/server-admin.md "Plugins", docs/protocol.md 4.1).
 *
 * The game reports its .wasm plugins in HELLO (protocol 3): name, version and the SHA-256 of
 * each file. `plugins = allow` (the default) lets every game in; `refuse` turns away a game with
 * any plugin; `whitelist` lets in only plugins whose hash is in plugins_whitelist.txt in the data
 * folder. The refused player reads which plugin it was. A modified game can lie about its
 * plugins: this stops casual use, not a determined cheater.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define SEEN_MAX  64      /* plugins remembered from logins, newest first */
#define WHITE_MAX 4096    /* whitelist entries */

struct plugin_ent {
    uint8_t sha[32];
    char name[32];
    char by[32];
    uint64_t when_ms;
    int refused;
};

static const char *const MODES[] = { "allow", "refuse", "whitelist" };

const char *p2s_plugins_mode_name(int mode) { return mode >= 0 && mode <= 2 ? MODES[mode] : "?"; }

int p2s_plugins_mode_parse(const char *name) {
    if (!name) return -1;
    char low[16];
    size_t n = 0;
    while (*name == ' ') name++;
    for (; name[n] && n + 1 < sizeof low; n++) low[n] = (char)tolower((unsigned char)name[n]);
    low[n] = '\0';
    while (n && low[n - 1] == ' ') low[--n] = '\0';
    for (int i = 0; i < 3; i++) if (!strcmp(low, MODES[i])) return i;
    if (!strcmp(low, "on") || !strcmp(low, "yes") || !strcmp(low, "0")) return P2S_PLUGINS_ALLOW;
    if (!strcmp(low, "off") || !strcmp(low, "no") || !strcmp(low, "1")) return P2S_PLUGINS_REFUSE;
    if (!strcmp(low, "2") || !strcmp(low, "list")) return P2S_PLUGINS_WHITELIST;
    return -1;
}

static void hex(const uint8_t *p, size_t n, char *out) {
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2 * i] = H[p[i] >> 4]; out[2 * i + 1] = H[p[i] & 15]; }
    out[2 * n] = '\0';
}

static int unhex32(const char *h, uint8_t out[32]) {
    for (int i = 0; i < 64; i++) {
        const int c = tolower((unsigned char)h[i]);
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return -1;
        if (i % 2) out[i / 2] |= (uint8_t)v; else out[i / 2] = (uint8_t)(v << 4);
    }
    return h[64] && !isspace((unsigned char)h[64]) ? -1 : 0;
}

static void say(char *out, size_t cap, const char *fmt, ...) {
    if (!out || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, cap, fmt, ap);
    va_end(ap);
}

static int same_text(const char *a, const char *b) {
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}

static void white_path(const p2s_server *s, char *out, size_t cap) {
    snprintf(out, cap, "%s/plugins_whitelist.txt", s->cfg.data_dir[0] ? s->cfg.data_dir : ".");
}

static int white_find(const p2s_server *s, const uint8_t sha[32]) {
    for (int i = 0; i < s->pl_nwhite; i++) if (!memcmp(s->pl_white[i].sha, sha, 32)) return i;
    return -1;
}

static int white_add(p2s_server *s, const uint8_t sha[32], const char *name, const char *by, uint64_t when) {
    if (s->pl_nwhite >= WHITE_MAX) return -1;
    if (s->pl_nwhite == s->pl_capwhite) {
        const int cap = s->pl_capwhite ? s->pl_capwhite * 2 : 32;
        struct plugin_ent *n = (struct plugin_ent *)realloc(s->pl_white, (size_t)cap * sizeof *n);
        if (!n) return -1;
        s->pl_white = n;
        s->pl_capwhite = cap;
    }
    struct plugin_ent *e = &s->pl_white[s->pl_nwhite++];
    memset(e, 0, sizeof *e);
    memcpy(e->sha, sha, 32);
    snprintf(e->name, sizeof e->name, "%s", name ? name : "");
    snprintf(e->by, sizeof e->by, "%s", by ? by : "");
    e->when_ms = when;
    return 0;
}

/* Tabs and line breaks would break a line of the file. */
static void clean(char *t) { for (; *t; t++) if (*t == '\t' || *t == '\n' || *t == '\r') *t = ' '; }

/* plugins_whitelist.txt: one hash a line, tab-separated: SHA-256 (hex), name, added by, added (ms
 * since 1970). Only the hash matters; a line that is not a hash is skipped with a warning. */
static int white_save(p2s_server *s) {
    char path[P2S_PATH_MAX + 40], tmp[P2S_PATH_MAX + 48];
    white_path(s, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { admin_make_data_dir(s); f = fopen(tmp, "wb"); }
    if (!f) return -1;
    fprintf(f, "# InfinityPlus1 server: plugins allowed when plugins = whitelist (docs/server-admin.md \"Plugins\").\n"
               "# One plugin file a line, tab-separated: its SHA-256 (64 hex digits), a name for people, who added\n"
               "# it, when (ms since 1970). Only the hash counts. Change it with /plugins allow|remove or the\n"
               "# window's Plugins page; edited by hand, /reload reads it again.\n");
    for (int i = 0; i < s->pl_nwhite; i++) {
        char h[65];
        hex(s->pl_white[i].sha, 32, h);
        fprintf(f, "%s\t%s\t%s\t%llu\n", h, s->pl_white[i].name[0] ? s->pl_white[i].name : "-",
                s->pl_white[i].by[0] ? s->pl_white[i].by : "-", (unsigned long long)s->pl_white[i].when_ms);
    }
    const int bad = ferror(f);
    if (fclose(f) != 0 || bad) { remove(tmp); return -1; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { remove(tmp); return -1; }
#else
    if (rename(tmp, path) != 0) { remove(tmp); return -1; }
#endif
    return 0;
}

static void white_load(p2s_server *s) {
    s->pl_nwhite = 0;
    char path[P2S_PATH_MAX + 40];
    white_path(s, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[512];
    int ln = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *p = line;
        while (*p == ' ') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || !*p) continue;
        uint8_t sha[32];
        if (strlen(p) < 64 || unhex32(p, sha) != 0) {
            if (bad++ < 5) slog(s, 1, "%s line %d: not a SHA-256 (skipped)", path, ln);
            continue;
        }
        char *fld[4] = { p, "", "", "0" };
        int k = 1;
        for (char *t = strchr(p, '\t'); t && k < 4; t = strchr(t + 1, '\t')) { *t = '\0'; fld[k++] = t + 1; }
        for (int i = 1; i < 4; i++) { char *e = fld[i] + strlen(fld[i]); while (e > fld[i] && (e[-1] == '\n' || e[-1] == '\r')) *--e = '\0'; }
        if (white_find(s, sha) >= 0) continue;
        white_add(s, sha, strcmp(fld[1], "-") ? fld[1] : "", strcmp(fld[2], "-") ? fld[2] : "", strtoull(fld[3], NULL, 10));
    }
    fclose(f);
    slog(s, 1, "plugins: %d allowed in %s%s", s->pl_nwhite, path, bad ? " (some lines skipped)" : "");
}

void plugins_init(p2s_server *s) {
    s->plugins_mode = s->cfg.plugins;
    s->pl_seen = (struct plugin_ent *)calloc(SEEN_MAX, sizeof *s->pl_seen);
    white_load(s);
    if (s->plugins_mode != P2S_PLUGINS_ALLOW)
        slog(s, 1, "plugins: %s%s", p2s_plugins_mode_name(s->plugins_mode),
             s->plugins_mode == P2S_PLUGINS_WHITELIST && !s->pl_nwhite ? " (the whitelist is empty: every game with a plugin is refused)" : "");
}

void plugins_reload(p2s_server *s) { white_load(s); }

void plugins_free(p2s_server *s) {
    free(s->pl_white);
    free(s->pl_seen);
    s->pl_white = s->pl_seen = NULL;
    s->pl_nwhite = s->pl_capwhite = s->pl_nseen = 0;
}

static void seen(p2s_server *s, const plugin_report *p, const char *player, int refused) {
    if (!s->pl_seen) return;
    int k = -1;
    for (int i = 0; i < s->pl_nseen && k < 0; i++) if (!memcmp(s->pl_seen[i].sha, p->sha256, 32)) k = i;
    if (k < 0) k = s->pl_nseen < SEEN_MAX ? s->pl_nseen++ : SEEN_MAX - 1;   /* full: the oldest goes */
    memmove(&s->pl_seen[1], &s->pl_seen[0], (size_t)k * sizeof *s->pl_seen);   /* to the front */
    struct plugin_ent *e = &s->pl_seen[0];
    memset(e, 0, sizeof *e);
    memcpy(e->sha, p->sha256, 32);
    snprintf(e->name, sizeof e->name, "%s%s%.15s", p->name, p->version[0] ? " " : "", p->version);
    clean(e->name);
    snprintf(e->by, sizeof e->by, "%s", player);
    e->when_ms = p2s_now_ms();
    e->refused = refused;
}

int plugins_check(p2s_server *s, const session *x, const plugin_report *p, int n, char *text, size_t cap) {
    int bad = -1, nbad = 0;
    for (int i = 0; i < n; i++) {
        const int ok = s->plugins_mode == P2S_PLUGINS_ALLOW ||
                       (s->plugins_mode == P2S_PLUGINS_WHITELIST && white_find(s, p[i].sha256) >= 0);
        if (!ok) { if (bad < 0) bad = i; nbad++; }
    }
    for (int i = 0; i < n; i++) {
        const int ok = s->plugins_mode == P2S_PLUGINS_ALLOW ||
                       (s->plugins_mode == P2S_PLUGINS_WHITELIST && white_find(s, p[i].sha256) >= 0);
        seen(s, &p[i], x->name, !ok);
        char h[65];
        hex(p[i].sha256, 32, h);
        slog(s, ok ? 2 : 1, "%s: plugin %s %s (sha256 %s)%s", who(x), p[i].name, p[i].version, h, ok ? "" : ": not allowed");
    }
    if (bad < 0) return 0;
    char more[48] = "";
    if (nbad > 1) snprintf(more, sizeof more, " (and %d more)", nbad - 1);
    const char *v = p[bad].version, *sp = v[0] ? " " : "";
    if (s->plugins_mode == P2S_PLUGINS_REFUSE)
        say(text, cap, "This server does not allow plugins. Turn off %s%s%s%s (F1: SETTINGS > PLUGINS, shown with plugins_menu=on in Plus1.ini) and connect again.",
            p[bad].name, sp, v, more);
    else
        say(text, cap, "This server does not allow the plugin %s%s%s%s. Turn it off (F1: SETTINGS > PLUGINS, shown with plugins_menu=on in Plus1.ini) and connect again.",
            p[bad].name, sp, v, more);
    return -1;
}

/* ---- Operations (audited) ------------------------------------------------------------------ */

int p2s_plugins_get(p2s_server *s) { return s->plugins_mode; }

int p2s_plugins_set(p2s_server *s, const char *by, int mode, char *out, size_t cap) {
    if (mode < P2S_PLUGINS_ALLOW || mode > P2S_PLUGINS_WHITELIST) {
        say(out, cap, "Plugins: allow, refuse or whitelist.");
        admin_audit(s, by, "plugins", "setting", 0, "not allow, refuse or whitelist");
        return -1;
    }
    s->plugins_mode = mode;
    say(out, cap, "Plugins: %s, from the next login (until a restart: plugins = %s in Plus1_server.ini keeps it).%s",
        MODES[mode], MODES[mode], mode == P2S_PLUGINS_WHITELIST && !s->pl_nwhite ? " The whitelist is empty." : "");
    admin_audit(s, by, "plugins", "setting", 1, MODES[mode]);
    return 0;
}

static void entry(const struct plugin_ent *e, p2s_plugin_entry *o) {
    memset(o, 0, sizeof *o);
    hex(e->sha, 32, o->sha256);
    snprintf(o->name, sizeof o->name, "%s", e->name);
    snprintf(o->by, sizeof o->by, "%s", e->by);
    o->when_ms = e->when_ms;
    o->refused = e->refused;
}

int p2s_plugins_whitelist(p2s_server *s, p2s_plugin_entry *out, int max) {
    for (int i = 0; out && i < s->pl_nwhite && i < max; i++) { entry(&s->pl_white[i], &out[i]); out[i].allowed = 1; }
    return s->pl_nwhite;
}

int p2s_plugins_seen(p2s_server *s, p2s_plugin_entry *out, int max) {
    for (int i = 0; out && i < s->pl_nseen && i < max; i++) {
        entry(&s->pl_seen[i], &out[i]);
        out[i].allowed = white_find(s, s->pl_seen[i].sha) >= 0;
    }
    return s->pl_nseen;
}

int p2s_plugin_allow(p2s_server *s, const char *by, const char *sha_hex, const char *name, char *out, size_t cap) {
    uint8_t sha[32];
    while (sha_hex && *sha_hex == ' ') sha_hex++;
    if (!sha_hex || strlen(sha_hex) < 64 || unhex32(sha_hex, sha) != 0) {
        say(out, cap, "Not a SHA-256: 64 hex digits (the log and /plugins show each plugin's).");
        admin_audit(s, by, "plugin allowed", sha_hex ? sha_hex : "", 0, "not a SHA-256");
        return -1;
    }
    char h[65], nm[32] = "";
    hex(sha, 32, h);
    if (name && *name) snprintf(nm, sizeof nm, "%s", name);
    else for (int i = 0; i < s->pl_nseen; i++) if (!memcmp(s->pl_seen[i].sha, sha, 32)) { snprintf(nm, sizeof nm, "%s", s->pl_seen[i].name); break; }
    clean(nm);
    if (white_find(s, sha) >= 0) { say(out, cap, "%s (%s) is already allowed.", h, nm[0] ? nm : "no name"); return 0; }
    if (white_add(s, sha, nm, by, p2s_now_ms()) != 0) {
        say(out, cap, "The whitelist is full (%d).", WHITE_MAX);
        admin_audit(s, by, "plugin allowed", h, 0, "the whitelist is full");
        return -1;
    }
    if (white_save(s) != 0) {
        s->pl_nwhite--;
        say(out, cap, "Not saved: cannot write plugins_whitelist.txt in the data folder.");
        admin_audit(s, by, "plugin allowed", h, 0, "cannot write the file");
        return -1;
    }
    say(out, cap, "Allowed: %s%s%s%s.", nm[0] ? nm : "", nm[0] ? " (" : "", h, nm[0] ? ")" : "");
    admin_audit(s, by, "plugin allowed", h, 1, nm);
    return 0;
}

int p2s_plugin_remove(p2s_server *s, const char *by, const char *what, char *out, size_t cap) {
    while (what && *what == ' ') what++;
    if (!what || !*what) { say(out, cap, "Which? A plugin's SHA-256 or its name."); return -1; }
    int k = -1, found = 0;
    uint8_t sha[32];
    if (strlen(what) >= 64 && unhex32(what, sha) == 0) { k = white_find(s, sha); found = k >= 0; }
    else
        for (int i = 0; i < s->pl_nwhite; i++)
            if (same_text(s->pl_white[i].name, what)) { if (!found++) k = i; }
    if (found != 1) {
        if (found) say(out, cap, "%d entries are named \"%s\": give the SHA-256.", found, what);
        else say(out, cap, "\"%s\" is not on the whitelist.", what);
        admin_audit(s, by, "plugin removed", what, 0, found ? "more than one has that name" : "not on the whitelist");
        return -1;
    }
    const struct plugin_ent gone = s->pl_white[k];
    memmove(&s->pl_white[k], &s->pl_white[k + 1], (size_t)(s->pl_nwhite - k - 1) * sizeof *s->pl_white);
    s->pl_nwhite--;
    char h[65];
    hex(gone.sha, 32, h);
    if (white_save(s) != 0) {
        white_add(s, gone.sha, gone.name, gone.by, gone.when_ms);
        say(out, cap, "Not saved: cannot write plugins_whitelist.txt in the data folder.");
        admin_audit(s, by, "plugin removed", h, 0, "cannot write the file");
        return -1;
    }
    say(out, cap, "Removed: %s%s%s%s. Players already in stay; it is refused from the next login.",
        gone.name[0] ? gone.name : "", gone.name[0] ? " (" : "", h, gone.name[0] ? ")" : "");
    admin_audit(s, by, "plugin removed", h, 1, gone.name);
    return 0;
}

/* /plugins [show] | allow|refuse|whitelist (the setting) | allow <sha256|seen number> [name] |
 * remove <sha256|name> */
int plugins_command(p2s_server *s, const char *by, int brief, const char *args, char *out, size_t cap) {
    char a[200];
    snprintf(a, sizeof a, "%s", args ? args : "");
    char *w1 = strtok(a, " "), *w2 = w1 ? strtok(NULL, " ") : NULL, *rest = w2 ? strtok(NULL, "") : NULL;
    if (w1 && !strcmp(w1, "allow") && w2) {
        char *end;
        const long k = strtol(w2, &end, 10);
        if (!*end && strlen(w2) < 4) {   /* a number from /plugins' "seen" list */
            if (k < 1 || k > s->pl_nseen) { say(out, cap, "No plugin %ld in the seen list (/plugins shows it).", k); return -1; }
            char h[65];
            hex(s->pl_seen[k - 1].sha, 32, h);
            return p2s_plugin_allow(s, by, h, rest && *rest ? rest : s->pl_seen[k - 1].name, out, cap) ? 1 : 0;
        }
        return p2s_plugin_allow(s, by, w2, rest, out, cap) ? 1 : 0;
    }
    if (w1 && (!strcmp(w1, "remove") || !strcmp(w1, "delete") || !strcmp(w1, "del"))) {
        char what[160];
        snprintf(what, sizeof what, "%s%s%s", w2 ? w2 : "", rest ? " " : "", rest ? rest : "");
        return p2s_plugin_remove(s, by, what, out, cap) ? 1 : 0;
    }
    if (w1 && strcmp(w1, "show") && strcmp(w1, "list")) {
        const int m = p2s_plugins_mode_parse(w1);
        if (m < 0 || w2) {
            say(out, cap, "/plugins [show]; /plugins allow|refuse|whitelist (the setting); /plugins allow <SHA-256 or seen number> [name]; "
                          "/plugins remove <SHA-256 or name>");
            return 1;
        }
        return p2s_plugins_set(s, by, m, out, cap) ? 1 : 0;
    }
    size_t n = 0;
#define ADD(...) do { if (n < cap) n += (size_t)snprintf(out + n, cap - n, __VA_ARGS__); } while (0)
    ADD("Plugins: %s. Whitelist: %d.", MODES[s->plugins_mode], s->pl_nwhite);
    const int lines = brief ? 4 : 50;
    for (int i = 0; i < s->pl_nwhite && i < lines; i++) {
        char h[65];
        hex(s->pl_white[i].sha, 32, h);
        ADD("\n  %.*s  %s", brief ? 12 : 64, h, s->pl_white[i].name);
    }
    if (s->pl_nwhite > lines) ADD("\n  ... %d more", s->pl_nwhite - lines);
    ADD("\nSeen at logins: %d%s", s->pl_nseen, s->pl_nseen ? " (allow one by its number: /plugins allow 1)" : ".");
    for (int i = 0; i < s->pl_nseen && i < (brief ? 4 : SEEN_MAX); i++) {
        char h[65];
        hex(s->pl_seen[i].sha, 32, h);
        ADD("\n  %d. %s  %.*s  %s%s", i + 1, s->pl_seen[i].name, brief ? 12 : 64, h,
            white_find(s, s->pl_seen[i].sha) >= 0 ? "allowed" : "not on the whitelist", s->pl_seen[i].refused ? ", refused" : "");
    }
#undef ADD
    return 0;
}
