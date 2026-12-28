/* The rates: five multipliers every player on the server gets, live.
 *
 * The server holds two sets: the live one (what players get now) and the saved one (rates.txt in
 * the data folder, read at the start). A change is live at once for everyone; it is written to
 * rates.txt only when the owner saves it, and "back to saved" makes the saved set live again.
 * Players get the live set in a RATES message (docs/protocol.md 4.7) after WELCOME and after
 * every change. A broken rates.txt is reported and never stops the server.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const NAMES[P2S_RATES] = { "experience", "drop", "rare", "meseta", "type_points" };
static const char *const LABELS[P2S_RATES] = { "experience", "drop rate", "rare drops", "meseta", "type points" };

const char *p2s_rate_name(int which) { return which >= 0 && which < P2S_RATES ? NAMES[which] : "?"; }
const char *p2s_rate_label(int which) { return which >= 0 && which < P2S_RATES ? LABELS[which] : "?"; }

int p2s_rate_which(const char *w) {
    static const struct { const char *name; int which; } A[] = {
        { "experience", P2S_RATE_EXP }, { "exp", P2S_RATE_EXP }, { "xp", P2S_RATE_EXP },
        { "drop", P2S_RATE_DROP }, { "drops", P2S_RATE_DROP }, { "drop_rate", P2S_RATE_DROP },
        { "rare", P2S_RATE_RARE }, { "rares", P2S_RATE_RARE }, { "rare_drops", P2S_RATE_RARE },
        { "meseta", P2S_RATE_MESETA }, { "money", P2S_RATE_MESETA },
        { "type_points", P2S_RATE_TYPE }, { "type", P2S_RATE_TYPE }, { "typepoints", P2S_RATE_TYPE },
        { "tp", P2S_RATE_TYPE } };
    if (!w) return -1;
    for (size_t i = 0; i < sizeof A / sizeof *A; i++) {
        const char *a = A[i].name, *b = w;
        while (*a && *b && (tolower((unsigned char)*b) == *a || (*b == '-' && *a == '_'))) { a++; b++; }
        if (!*a && !*b) return A[i].which;
    }
    return -1;
}

/* Thousandths, 0 .. 100,000: what the wire carries and what is kept. */
static uint32_t milli(double v) {
    if (!(v >= 0.0)) return 0;          /* NaN too */
    if (v > P2S_RATE_MAX) v = P2S_RATE_MAX;
    return (uint32_t)floor(v * 1000.0 + 0.5);
}

int p2s_rate_parse(const char *text, double *out) {
    if (!text) return -1;
    while (*text == ' ' || *text == '\t') text++;
    if (*text == 'x' || *text == 'X') text++;
    char *end = NULL;
    errno = 0;
    double v = strtod(text, &end);
    if (end == text || errno) return -1;
    if (*end == 'x' || *end == 'X') end++;
    else if (*end == '%') { v /= 100.0; end++; }
    while (*end == ' ' || *end == '\t') end++;
    if (*end || !(v >= 0.0) || v > P2S_RATE_MAX) return -1;
    *out = (double)milli(v) / 1000.0;
    return 0;
}

static void fmt_rate(uint32_t m, char *out, size_t cap) {
    if (m % 1000 == 0) snprintf(out, cap, "%u", m / 1000);
    else {
        snprintf(out, cap, "%u.%03u", m / 1000, m % 1000);
        for (size_t n = strlen(out); n && out[n - 1] == '0'; n--) out[n - 1] = '\0';
    }
}

/* "experience x2, drop rate x1, ..." */
static void rates_text(const uint32_t m[P2S_RATES], char *out, size_t cap) {
    out[0] = '\0';
    for (int i = 0; i < P2S_RATES; i++) {
        char v[24];
        fmt_rate(m[i], v, sizeof v);
        const size_t used = strlen(out);
        snprintf(out + used, cap - used, "%s%s x%s", i ? ", " : "", LABELS[i], v);
    }
}

static void rates_path(const p2s_server *s, char *out, size_t cap) {
    snprintf(out, cap, "%s/rates.txt", s->cfg.data_dir[0] ? s->cfg.data_dir : ".");
}

/* rates.txt over `m` (missing keys keep their value). 1 when the file was read, 0 when there is
 * none, -1 when it is broken in places (those lines are skipped; `why` says the first). */
static int rates_read(p2s_server *s, uint32_t m[P2S_RATES], char *why, size_t cap) {
    char path[P2S_PATH_MAX + 32];
    rates_path(s, path, sizeof path);
    if (why && cap) why[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char line[512];
    int ln = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *l = line;
        if (ln == 1 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) l += 3;
        l[strcspn(l, "\r\n")] = '\0';
        while (*l == ' ' || *l == '\t') l++;
        if (!*l || *l == '#' || *l == ';') continue;
        char *eq = strchr(l, '=');
        double v;
        int which = -1;
        if (eq) {
            *eq = '\0';
            for (char *e = eq; e > l && (e[-1] == ' ' || e[-1] == '\t'); e--) e[-1] = '\0';
            which = p2s_rate_which(l);
        }
        if (!eq || which < 0 || p2s_rate_parse(eq + 1, &v) != 0) {
            slog(s, 1, "%s line %d: not a rate (skipped; each line is a name = a number from 0 to 100)", path, ln);
            if (!bad && why && cap) snprintf(why, cap, "line %d is not a rate", ln);
            bad++;
            continue;
        }
        m[which] = milli(v);
    }
    fclose(f);
    return bad ? -1 : 1;
}

static void rates_send(p2s_server *s, session *only) {
    uint8_t b[8 + 4 * P2S_RATES];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_RATES);
    po_w_u8(&w, 0);                       /* flags: none yet */
    po_w_u8(&w, P2S_RATES);
    for (int i = 0; i < P2S_RATES; i++) po_w_u32(&w, s->rates_live[i]);
    if (w.err) return;
    if (only) { send_msg(s, only, PO_CH_CONTROL, w.p, w.len); return; }
    if (s->nready <= 0) return;
    session **to = (session **)malloc((size_t)s->nready * sizeof *to);
    if (!to) return;
    int count = 0;
    for (int i = 0; i < s->nsessions && count < s->nready; i++)
        if (s->sessions[i].state == S_READY) to[count++] = &s->sessions[i];
    send_many(s, to, count, PO_CH_CONTROL, w.p, w.len);
    free(to);
}

void rates_init(p2s_server *s) {
    for (int i = 0; i < P2S_RATES; i++) s->rates_saved[i] = 1000;
    char why[64];
    char path[P2S_PATH_MAX + 32];
    rates_path(s, path, sizeof path);
    const int r = rates_read(s, s->rates_saved, why, sizeof why);
    memcpy(s->rates_live, s->rates_saved, sizeof s->rates_live);
    char t[200];
    rates_text(s->rates_live, t, sizeof t);
    if (r) slog(s, 0, "rates: %s (from %s%s)", t, path, r < 0 ? "; some lines skipped" : "");
}

void rates_welcome(p2s_server *s, session *x) { rates_send(s, x); }

void p2s_rates_get(p2s_server *s, p2s_rates *live, p2s_rates *saved) {
    for (int i = 0; i < P2S_RATES; i++) {
        if (live) live->v[i] = (double)s->rates_live[i] / 1000.0;
        if (saved) saved->v[i] = (double)s->rates_saved[i] / 1000.0;
    }
}

static void say(char *out, size_t cap, const char *fmt, ...) {
    if (!out || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, cap, fmt, ap);
    va_end(ap);
}

int p2s_rates_set(p2s_server *s, const char *by, const p2s_rates *r, char *out, size_t cap) {
    uint32_t m[P2S_RATES];
    for (int i = 0; i < P2S_RATES; i++) {
        const double v = r ? r->v[i] : 1.0;
        if (!(v >= 0.0) || v > P2S_RATE_MAX) {
            say(out, cap, "The %s rate must be a number from 0 to %g.", LABELS[i], P2S_RATE_MAX);
            admin_audit(s, by, "rates", "live", 0, "out of range");
            return -1;
        }
        m[i] = milli(v);
    }
    char t[200];
    rates_text(m, t, sizeof t);
    const int same = !memcmp(m, s->rates_live, sizeof m);
    memcpy(s->rates_live, m, sizeof m);
    rates_send(s, NULL);
    const int saved = !memcmp(m, s->rates_saved, sizeof m);
    say(out, cap, "%s for %d player%s online: %s.%s", same ? "Unchanged" : "Now live", s->nready,
        s->nready == 1 ? "" : "s", t, saved ? "" : " Not saved yet (/rates save keeps them).");
    admin_audit(s, by, "rates", "live", 1, t);
    return 0;
}

int p2s_rates_save(p2s_server *s, const char *by, char *out, size_t cap) {
    char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
    rates_path(s, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    admin_make_data_dir(s);
    FILE *f = fopen(tmp, "wb");
    int ok = f != NULL;
    if (f) {
        fprintf(f, "# The rates every player on this server gets (docs/server-admin.md).\n"
                   "# 1 is the game as made, 2 doubles it, 0.5 halves it; each from 0 to 100.\n"
                   "# The server writes this file when the owner saves the rates.\n");
        for (int i = 0; i < P2S_RATES; i++) {
            char v[24];
            fmt_rate(s->rates_live[i], v, sizeof v);
            fprintf(f, "%s = %s\n", NAMES[i], v);
        }
        ok = !ferror(f);
        ok = fclose(f) == 0 && ok;
    }
    if (ok) {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    char t[200];
    rates_text(s->rates_live, t, sizeof t);
    if (!ok) {
        remove(tmp);
        say(out, cap, "The rates could not be saved in %s (%s).", path, strerror(errno));
        admin_audit(s, by, "rates", "saved", 0, strerror(errno));
        return -1;
    }
    memcpy(s->rates_saved, s->rates_live, sizeof s->rates_saved);
    say(out, cap, "Saved (the server starts with them): %s.", t);
    admin_audit(s, by, "rates", "saved", 1, t);
    return 0;
}

int p2s_rates_revert(p2s_server *s, const char *by, char *out, size_t cap) {
    uint32_t m[P2S_RATES];
    for (int i = 0; i < P2S_RATES; i++) m[i] = 1000;
    char why[64];
    const int r = rates_read(s, m, why, sizeof why);
    memcpy(s->rates_saved, m, sizeof m);
    memcpy(s->rates_live, m, sizeof m);
    rates_send(s, NULL);
    char t[200];
    rates_text(m, t, sizeof t);
    say(out, cap, "Back to the saved rates%s, live for %d player%s: %s.%s%s", r == 0 ? " (none saved: the game's own)" : "",
        s->nready, s->nready == 1 ? "" : "s", t, r < 0 ? " rates.txt: " : "", r < 0 ? why : "");
    admin_audit(s, by, "rates", "back to saved", 1, t);
    return 0;
}

/* /rates [show] | /rates set <name> <value> [<name> <value> ...] | /rates <name> <value> ...
 * | /rates all <value> | /rates default | /rates save | /rates revert */
int rates_command(p2s_server *s, const char *by, const char *args, char *out, size_t cap) {
    char w[48];
    const char *p = args;
    const char *q = p;
    while (*q == ' ' || *q == '\t') q++;
    size_t n = 0;
    while (q[n] && q[n] != ' ' && q[n] != '\t' && n + 1 < sizeof w) { w[n] = (char)tolower((unsigned char)q[n]); n++; }
    w[n] = '\0';
    if (!w[0] || !strcmp(w, "show") || !strcmp(w, "list")) {
        char live[200], saved[200];
        rates_text(s->rates_live, live, sizeof live);
        rates_text(s->rates_saved, saved, sizeof saved);
        if (!memcmp(s->rates_live, s->rates_saved, sizeof s->rates_live)) say(out, cap, "Rates (live and saved): %s.", live);
        else say(out, cap, "Rates live: %s.\nSaved (the next start, /rates revert): %s.", live, saved);
        return 0;
    }
    if (!strcmp(w, "save")) return p2s_rates_save(s, by, out, cap) ? 1 : 0;
    if (!strcmp(w, "revert") || !strcmp(w, "saved") || !strcmp(w, "back")) return p2s_rates_revert(s, by, out, cap) ? 1 : 0;
    p2s_rates r;
    p2s_rates_get(s, &r, NULL);
    if (!strcmp(w, "default") || !strcmp(w, "reset")) {
        for (int i = 0; i < P2S_RATES; i++) r.v[i] = 1.0;
        return p2s_rates_set(s, by, &r, out, cap) ? 1 : 0;
    }
    if (!strcmp(w, "set")) p = q + n;
    /* Pairs: <name> <value>, or all <value>. */
    int pairs = 0;
    for (;;) {
        char name[48], val[48];
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        size_t k = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '=') { if (k + 1 < sizeof name) name[k++] = *p; p++; }
        name[k] = '\0';
        while (*p == ' ' || *p == '\t' || *p == '=') p++;
        k = 0;
        while (*p && *p != ' ' && *p != '\t') { if (k + 1 < sizeof val) val[k++] = *p; p++; }
        val[k] = '\0';
        double v;
        const int all = !strcmp(name, "all") || !strcmp(name, "ALL");
        const int which = all ? 0 : p2s_rate_which(name);
        if (which < 0) {
            say(out, cap, "\"%s\" is not a rate: experience, drop, rare, meseta, type_points (or all).", name);
            return 1;
        }
        if (!val[0] || p2s_rate_parse(val, &v) != 0) {
            say(out, cap, "\"%s\" is not a rate: a number from 0 to %g (1 is the game as made; 2, x2 and 200%% double it).",
                val, P2S_RATE_MAX);
            return 1;
        }
        if (all) for (int i = 0; i < P2S_RATES; i++) r.v[i] = v;
        else r.v[which] = v;
        pairs++;
    }
    if (!pairs) {
        say(out, cap, "/rates [show] | /rates set <name> <value> ... | /rates all <value> | /rates default | /rates save | "
                      "/rates revert");
        return 1;
    }
    return p2s_rates_set(s, by, &r, out, cap) ? 1 : 0;
}
