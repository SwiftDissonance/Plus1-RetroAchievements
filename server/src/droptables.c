/* Drop tables (docs/server-admin.md "Drop tables"; docs/protocol.md 4.13).
 *
 * The game's own tables come from the owner's disc (droptables_game.bin, enemies.txt: made by the
 * console's --disc or infinityplus1-gamedata data; see server/src/gamedata.c for the formats). The
 * owner's edits are row patches on top: live ones, sent to every player (TABLES), and saved ones
 * (droptables.txt, written only on save). A broken line in droptables.txt is skipped with a
 * warning (the game's row stays); nothing here can stop the server.
 *
 * Rows, as in the game: own (an enemy's own item: 3 codes, 2 u16 chances), enemy (the enemy's
 * drop: type, type, 3 u16 kinds, 5 u16 rares, u16 meseta min, max, 5 rare codes), area (a code,
 * 10 u16 chances), object (4 x {3 codes, 3 u16 chances}). Chances are out of 50,000 (the roll).
 * The kinds are tried in order, each with its own roll: own item, area item, meseta.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { K_OWN = 1, K_ENEMY, K_AREA, K_OBJECT };
static const int ROWLEN[5] = { 0, 16, 42, 24, 72 };
static const char *const KNAME[5] = { "", "own", "enemy", "area", "object" };
#define ROLL 50000u

struct dt_table { uint16_t index, e_n, a_n, o_n; uint8_t *data; };   /* data: own, enemy, area, object rows */
struct dt_patch { uint16_t table; uint8_t kind; uint16_t row; uint8_t bytes[72]; };

static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void p16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint32_t gcode(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void pcode(uint8_t *p, uint32_t c) { p[0] = (uint8_t)(c >> 24); p[1] = (uint8_t)(c >> 16); p[2] = (uint8_t)(c >> 8); p[3] = (uint8_t)c; }

static void data_path(const p2s_server *s, const char *name, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", s->cfg.data_dir[0] ? s->cfg.data_dir : ".", name);
}

/* A kind's chance: the game's roll is 0-49,999 and the kind wins when its value is at least the roll. */
static double kind_chance(unsigned k) { return k >= ROLL ? 1.0 : (k + 1) / (double)ROLL; }

static struct dt_table *table_of(p2s_server *s, int index) {
    for (int i = 0; i < s->dt_n; i++) if (s->dt[i].index == index) return &s->dt[i];
    return NULL;
}

static int rows_of(const struct dt_table *t, int kind) {
    return kind == K_OWN || kind == K_ENEMY ? t->e_n : kind == K_AREA ? t->a_n : kind == K_OBJECT ? t->o_n : 0;
}

/* The game's row. */
static const uint8_t *game_row(const struct dt_table *t, int kind, int row) {
    if (row < 0 || row >= rows_of(t, kind)) return NULL;
    size_t o = 0;
    if (kind == K_OWN) return t->data + 16u * row;
    o = 16u * t->e_n;
    if (kind == K_ENEMY) return t->data + o + 42u * row;
    o += 42u * t->e_n;
    if (kind == K_AREA) return t->data + o + 24u * row;
    o += 24u * t->a_n;
    return t->data + o + 72u * row;
}

static struct dt_patch *find_patch(struct dt_patch *p, int n, int table, int kind, int row) {
    for (int i = 0; i < n; i++) if (p[i].table == table && p[i].kind == kind && p[i].row == row) return &p[i];
    return NULL;
}

/* The row as it is now (live). */
static const uint8_t *live_row(p2s_server *s, const struct dt_table *t, int kind, int row) {
    const struct dt_patch *p = find_patch(s->dt_live, s->dt_live_n, t->index, kind, row);
    return p ? p->bytes : game_row(t, kind, row);
}

/* Set a live row; a row back to the game's drops its patch. 0, or -1 (out of memory). */
static int put_patch(struct dt_patch **arr, int *n, int *cap, const struct dt_table *t, int kind, int row, const uint8_t *bytes) {
    struct dt_patch *p = find_patch(*arr, *n, t->index, kind, row);
    const uint8_t *g = game_row(t, kind, row);
    if (g && !memcmp(g, bytes, (size_t)ROWLEN[kind])) {
        if (p) *p = (*arr)[--*n];
        return 0;
    }
    if (!p) {
        if (*n == *cap) {
            const int nc = *cap ? *cap * 2 : 64;
            struct dt_patch *na = realloc(*arr, (size_t)nc * sizeof *na);
            if (!na) return -1;
            *arr = na;
            *cap = nc;
        }
        p = &(*arr)[(*n)++];
        memset(p, 0, sizeof *p);
        p->table = t->index;
        p->kind = (uint8_t)kind;
        p->row = (uint16_t)row;
    }
    memcpy(p->bytes, bytes, (size_t)ROWLEN[kind]);
    return 0;
}

/* ---- Names ---- */

static const char *enemy_name(p2s_server *s, int type) {
    return type > 0 && type < s->dt_enemy_n && s->dt_enemies[type][0] ? s->dt_enemies[type] : NULL;
}

/* The enemy a row is for: an enemy row says its type in its first byte (the game finds the row by it:
 * 0x08ABD744; it is not always the row number), and which own-item row it uses in its second. */
static const char *row_enemy(p2s_server *s, const struct dt_table *t, int kind, int row) {
    if (!t || kind == K_ENEMY) { const uint8_t *g = t ? game_row(t, K_ENEMY, row) : NULL; return g ? enemy_name(s, g[0]) : NULL; }
    if (kind != K_OWN) return NULL;
    for (int k = 0; k < t->e_n; k++) {
        const uint8_t *g = game_row(t, K_ENEMY, k);
        if (g[1] == row && enemy_name(s, g[0])) return enemy_name(s, g[0]);
    }
    return NULL;
}

/* A real enemy's row: an enemy row with a type (0 is unused), or an own row such a row uses. Not by
 * name: some types (stronger kinds of an enemy, say) have none. */
static int row_real(const struct dt_table *t, int kind, int row) {
    for (int k = 0; k < t->e_n; k++) {
        const uint8_t *g = game_row(t, K_ENEMY, k);
        if (g[0] && (kind == K_ENEMY ? k == row : g[1] == row)) return 1;
    }
    return 0;
}

/* A table's area and the rest of what picks it. The area: its set's fields and first two missions
 * from areas.txt (gamedata.c, "Area names"), else "Area set N". The 30 files from 680 are the
 * game's own made-up missions, by a field number (0x08ABC7F8) not named on the disc. */
static void table_parts(p2s_server *s, int index, char *area, size_t acap, char *slot, size_t scap, const char **missions) {
    /* the slots of a set: tiers 0-2 by level; 3-4 the game's special case (+12: 0x08ABD4E4) of 0-1 */
    static const char *const TIER[5] = { "levels 1-99", "levels 100-199", "levels 200+", "special, levels 1-99", "special, levels 100-199" };
    static const char *const TYPE[4] = { "Hunter", "Ranger", "Force", "Vanguard" };
    *missions = "";
    if (index >= 680) {
        snprintf(area, acap, "Made-up missions, field %d", (index - 680) % 10 + 1);
        snprintf(slot, scap, "%s", TIER[((index - 680) / 10) % 3]);
        return;
    }
    const int set = index / 20;
    snprintf(slot, scap, "%s, %s", TIER[(index % 20) / 4], TYPE[index % 4]);
    const struct dt_area *a = s && s->dt_areas ? &s->dt_areas[set] : NULL;
    if (!a || (!a->fields[0] && !a->missions[0])) { snprintf(area, acap, "Area set %d", set + 1); return; }
    *missions = a->missions;
    /* the first two missions */
    char two[140];
    const char *c1 = strstr(a->missions, ", "), *c2 = c1 ? strstr(c1 + 2, ", ") : NULL;
    const size_t tl = c2 ? (size_t)(c2 - a->missions) : strlen(a->missions);
    snprintf(two, sizeof two, "%.*s", (int)(tl < sizeof two ? tl : sizeof two - 1), a->missions);
    if (a->fields[0] && two[0]) snprintf(area, acap, "%s (%s)", a->fields, two);
    else snprintf(area, acap, "%s", a->fields[0] ? a->fields : two);
}

void p2s_droptable_label(p2s_server *s, int index, char *out, size_t cap) {
    char area[160], slot[48];
    const char *m;
    table_parts(s, index, area, sizeof area, slot, sizeof slot, &m);
    snprintf(out, cap, "%s, %s", area, slot);
}

/* "03040500 Heart Key Spellstone", "-" for none */
static void code_text(p2s_server *s, uint32_t c, char *out, size_t cap) {
    if (!c) { snprintf(out, cap, "-"); return; }
    const char *n = p2s_item_name(s, c);
    snprintf(out, cap, n ? "%08X %s" : "%08X", c, n ? n : "");
}

/* An item in a sentence: its name, else its code; none: "-". */
static void item_word(p2s_server *s, uint32_t c, char *out, size_t cap) {
    const char *n = c ? p2s_item_name(s, c) : NULL;
    if (!c) snprintf(out, cap, "-");
    else if (n) snprintf(out, cap, "%s", n);
    else snprintf(out, cap, "%08X", c);
}

/* ---- Loading ---- */

void droptables_free(p2s_server *s) {
    for (int i = 0; i < s->dt_n; i++) free(s->dt[i].data);
    free(s->dt);
    free(s->dt_live);
    free(s->dt_saved);
    free(s->dt_enemies);
    free(s->dt_areas);
    s->dt = NULL; s->dt_live = s->dt_saved = NULL; s->dt_enemies = NULL; s->dt_areas = NULL;
    s->dt_n = s->dt_live_n = s->dt_saved_n = s->dt_live_cap = s->dt_saved_cap = s->dt_enemy_n = 0;
}

static void load_game(p2s_server *s) {
    char path[P2S_PATH_MAX + 32];
    data_path(s, "droptables_game.bin", path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "P2DT", 4) || h[4] != 1) { fclose(f); slog(s, 1, "droptables_game.bin: not a drop table file (make it again from the disc)"); return; }
    const uint32_t n = h[8] | h[9] << 8 | (uint32_t)h[10] << 16 | (uint32_t)h[11] << 24;
    if (n > 4096) { fclose(f); return; }
    s->dt = calloc(n ? n : 1, sizeof *s->dt);
    if (!s->dt) { fclose(f); return; }
    for (uint32_t i = 0; i < n; i++) {
        uint8_t th[8];
        if (fread(th, 1, 8, f) != 8) break;
        struct dt_table *t = &s->dt[s->dt_n];
        t->index = g16(th); t->e_n = g16(th + 2); t->a_n = g16(th + 4); t->o_n = g16(th + 6);
        if (t->e_n > 4096 || t->a_n > 4096 || t->o_n > 4096) break;
        const size_t len = 58u * t->e_n + 24u * t->a_n + 72u * t->o_n;
        t->data = malloc(len ? len : 1);
        if (!t->data || fread(t->data, 1, len, f) != len) { free(t->data); t->data = NULL; break; }
        s->dt_n++;
    }
    fclose(f);
    data_path(s, "enemies.txt", path, sizeof path);
    f = fopen(path, "rb");
    if (f) {
        s->dt_enemies = calloc(512, sizeof *s->dt_enemies);
        char line[200];
        while (s->dt_enemies && fgets(line, sizeof line, f)) {
            char *tab = strchr(line, '\t');
            if (line[0] == '#' || !tab) continue;
            const int k = atoi(line);
            if (k <= 0 || k >= 512) continue;
            char *nm = tab + 1, *e = nm + strlen(nm);
            while (e > nm && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
            snprintf(s->dt_enemies[k], sizeof s->dt_enemies[k], "%s", nm);
            if (k + 1 > s->dt_enemy_n) s->dt_enemy_n = k + 1;
        }
        fclose(f);
    }
    /* areas.txt: set (1-34) TAB fields TAB missions */
    data_path(s, "areas.txt", path, sizeof path);
    f = fopen(path, "rb");
    if (f) {
        s->dt_areas = calloc(34, sizeof *s->dt_areas);
        char line[1000];
        while (s->dt_areas && fgets(line, sizeof line, f)) {
            char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            const int k = atoi(line);
            if (line[0] == '#' || !t2 || k < 1 || k > 34) continue;
            *t1 = *t2 = 0;
            char *e = t2 + 1 + strlen(t2 + 1);
            while (e > t2 + 1 && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
            snprintf(s->dt_areas[k - 1].fields, sizeof s->dt_areas[k - 1].fields, "%s", t1 + 1);
            snprintf(s->dt_areas[k - 1].missions, sizeof s->dt_areas[k - 1].missions, "%s", t2 + 1);
        }
        fclose(f);
    }
}

/* ---- One row as text, and back (droptables.txt and /droptable set) ---- */

static void row_line(const struct dt_patch *p, char *out, size_t cap) {
    const uint8_t *b = p->bytes;
    size_t o = (size_t)snprintf(out, cap, "%u %s %u", p->table, KNAME[p->kind], p->row);
    if (p->kind == K_OWN)
        o += (size_t)snprintf(out + o, cap - o, " %08X %08X %08X %u %u", gcode(b), gcode(b + 4), gcode(b + 8), g16(b + 12), g16(b + 14));
    else if (p->kind == K_ENEMY) {
        o += (size_t)snprintf(out + o, cap - o, " %u %u %u  %u %u %u %u %u  %u %u ", g16(b + 2), g16(b + 4), g16(b + 6), g16(b + 8),
                              g16(b + 10), g16(b + 12), g16(b + 14), g16(b + 16), g16(b + 18), g16(b + 20));
        for (int i = 0; i < 5 && o < cap; i++) o += (size_t)snprintf(out + o, cap - o, " %08X", gcode(b + 22 + 4 * i));
    } else if (p->kind == K_AREA) {
        o += (size_t)snprintf(out + o, cap - o, " %08X ", gcode(b));
        for (int i = 0; i < 10 && o < cap; i++) o += (size_t)snprintf(out + o, cap - o, " %u", g16(b + 4 + 2 * i));
    } else {
        for (int v = 0; v < 4 && o < cap; v++) {
            const uint8_t *q = b + 18 * v;
            o += (size_t)snprintf(out + o, cap - o, "  %08X %08X %08X %u %u %u", gcode(q), gcode(q + 4), gcode(q + 8), g16(q + 12),
                                  g16(q + 14), g16(q + 16));
        }
    }
}

static const char *word(const char *p, char *w, size_t cap) {
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') { if (n + 1 < cap) w[n++] = *p; p++; }
    w[n] = 0;
    return p;
}

static int num(const char *w, unsigned max, unsigned *v) {
    char *e = NULL;
    const unsigned long x = strtoul(w, &e, 10);
    if (!w[0] || !e || *e || x > max) return -1;
    *v = (unsigned)x;
    return 0;
}

/* An item: 8 hex digits, "-" or 0 for none. */
static int item(p2s_server *s, const char *w, uint32_t *c, char *why, size_t cap) {
    if (!strcmp(w, "-") || !strcmp(w, "0")) { *c = 0; return 0; }
    if (p2s_item_code_parse(w, c)) { snprintf(why, cap, "\"%s\" is not an item code (8 hex digits, or - for none)", w); return -1; }
    if (*c && s->nitems && !p2s_item_name(s, *c)) { snprintf(why, cap, "no item %08X in the game (/items)", *c); return -1; }
    return 0;
}

static int chance(const char *w, unsigned *v, char *why, size_t cap) {
    if (num(w, ROLL, v)) { snprintf(why, cap, "\"%s\" is not a chance from 0 to %u", w, ROLL); return -1; }
    return 0;
}

/* Fill `b` (starting from `base`) from the words of a full row; 0, or -1 with why. */
static int parse_row(p2s_server *s, int kind, const char *p, const uint8_t *base, uint8_t *b, char *why, size_t cap) {
    char w[40];
    unsigned v;
    uint32_t c;
    memcpy(b, base, (size_t)ROWLEN[kind]);
    if (kind == K_OWN) {
        for (int i = 0; i < 3; i++) { p = word(p, w, sizeof w); if (item(s, w, &c, why, cap)) return -1; pcode(b + 4 * i, c); }
        for (int i = 0; i < 2; i++) { p = word(p, w, sizeof w); if (chance(w, &v, why, cap)) return -1; p16(b + 12 + 2 * i, v); }
    } else if (kind == K_ENEMY) {
        for (int i = 0; i < 8; i++) { p = word(p, w, sizeof w); if (chance(w, &v, why, cap)) return -1; p16(b + 2 + 2 * i, v); }
        unsigned lo, hi;
        p = word(p, w, sizeof w);
        if (num(w, 65535, &lo)) { snprintf(why, cap, "\"%s\" is not a meseta amount (0-65535)", w); return -1; }
        p = word(p, w, sizeof w);
        if (num(w, 65535, &hi) || hi < lo) { snprintf(why, cap, "the meseta's most must be a number from its least to 65535"); return -1; }
        p16(b + 18, lo); p16(b + 20, hi);
        for (int i = 0; i < 5; i++) { p = word(p, w, sizeof w); if (item(s, w, &c, why, cap)) return -1; pcode(b + 22 + 4 * i, c); }
    } else if (kind == K_AREA) {
        p = word(p, w, sizeof w);
        if (item(s, w, &c, why, cap)) return -1;
        pcode(b, c);
        for (int i = 0; i < 10; i++) { p = word(p, w, sizeof w); if (chance(w, &v, why, cap)) return -1; p16(b + 4 + 2 * i, v); }
    } else {
        for (int k = 0; k < 4; k++) {
            uint8_t *q = b + 18 * k;
            for (int i = 0; i < 3; i++) { p = word(p, w, sizeof w); if (item(s, w, &c, why, cap)) return -1; pcode(q + 4 * i, c); }
            for (int i = 0; i < 3; i++) { p = word(p, w, sizeof w); if (chance(w, &v, why, cap)) return -1; p16(q + 12 + 2 * i, v); }
        }
    }
    p = word(p, w, sizeof w);
    if (w[0]) { snprintf(why, cap, "too many values (\"%s\")", w); return -1; }
    return 0;
}

static int kind_of(const char *w) {
    for (int k = 1; k <= 4; k++) if (!strcmp(w, KNAME[k])) return k;
    if (!strcmp(w, "enemies")) return K_ENEMY;
    if (!strcmp(w, "objects") || !strcmp(w, "box") || !strcmp(w, "boxes")) return K_OBJECT;
    return 0;
}

/* droptables.txt -> the saved patches (and live = saved). */
static void load_saved(p2s_server *s) {
    s->dt_saved_n = 0;
    char path[P2S_PATH_MAX + 32];
    data_path(s, "droptables.txt", path, sizeof path);
    FILE *f = fopen(path, "rb");
    int bad = 0, lines = 0;
    if (f) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            lines++;
            const char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (!*p || *p == '#' || *p == '\r' || *p == '\n') continue;
            char w[40], why[160];
            unsigned ti, ri;
            p = word(p, w, sizeof w);
            const int okt = !num(w, 65535, &ti);
            p = word(p, w, sizeof w);
            const int kind = kind_of(w);
            p = word(p, w, sizeof w);
            const int okr = !num(w, 65535, &ri);
            struct dt_table *t = okt ? table_of(s, (int)ti) : NULL;
            const uint8_t *g = t && kind && okr ? game_row(t, kind, (int)ri) : NULL;
            uint8_t b[72];
            if (!g || parse_row(s, kind, p, g, b, why, sizeof why) ||
                put_patch(&s->dt_saved, &s->dt_saved_n, &s->dt_saved_cap, t, kind, (int)ri, b)) {
                if (!g) snprintf(why, sizeof why, "no such table, kind or row");
                slog(s, 1, "droptables.txt line %d skipped (the game's row is used): %s", lines, why);
                bad++;
            }
        }
        fclose(f);
    }
    free(s->dt_live);
    s->dt_live = NULL;
    s->dt_live_cap = s->dt_live_n = 0;
    if (s->dt_saved_n) {
        s->dt_live = malloc((size_t)s->dt_saved_n * sizeof *s->dt_live);
        if (s->dt_live) { memcpy(s->dt_live, s->dt_saved, (size_t)s->dt_saved_n * sizeof *s->dt_live); s->dt_live_n = s->dt_live_cap = s->dt_saved_n; }
    }
    if (s->dt_n || f) slog(s, bad ? 1 : 0, "drop tables: %d from the game, %d changed rows saved%s", s->dt_n, s->dt_saved_n, bad ? " (lines skipped: see above)" : "");
}

void droptables_init(p2s_server *s) {
    load_game(s);
    load_saved(s);
}

/* ---- TABLES to the players (docs/protocol.md 4.13) ---- */

static void tables_send(p2s_server *s, session *only) {
    /* one or more messages: u8 flags (1: the first: forget the old ones), u16 count, then
     * count x {u16 table, u8 kind, u16 row, the row's bytes} */
    int i = 0, first = 1;
    do {
        uint8_t b[PO_PACKET_MAX];
        po_w w;
        po_w_init(&w, b, sizeof b - 200);
        po_w_u8(&w, PO_TABLES);
        po_w_u8(&w, first ? 1 : 0);
        const size_t count_at = w.len;
        po_w_u16(&w, 0);
        int n = 0;
        for (; i < s->dt_live_n && w.len + 80 < sizeof b - 200; i++, n++) {
            const struct dt_patch *p = &s->dt_live[i];
            po_w_u16(&w, p->table);
            po_w_u8(&w, p->kind);
            po_w_u16(&w, p->row);
            po_w_bytes(&w, p->bytes, (size_t)ROWLEN[p->kind]);
        }
        if (w.err) return;
        b[count_at] = (uint8_t)n;
        b[count_at + 1] = (uint8_t)(n >> 8);
        if (only) send_msg(s, only, PO_CH_CONTROL, w.p, w.len);
        else
            for (int k = 0; k < s->nsessions; k++)
                if (s->sessions[k].state == S_READY) send_msg(s, &s->sessions[k], PO_CH_CONTROL, w.p, w.len);
        first = 0;
    } while (i < s->dt_live_n);
}

void droptables_welcome(p2s_server *s, session *x) {
    if (s->dt_live_n) tables_send(s, x);
}

/* ---- The API and the commands ---- */

int p2s_droptables(p2s_server *s, p2s_droptable *out, int max) {
    for (int i = 0; i < s->dt_n && i < max && out; i++) {
        const struct dt_table *t = &s->dt[i];
        out[i].index = t->index;
        out[i].enemies = t->e_n;
        out[i].area_items = t->a_n;
        out[i].objects = t->o_n;
        out[i].changed = 0;
        for (int k = 0; k < s->dt_live_n; k++) out[i].changed += s->dt_live[k].table == t->index;
        const char *m;
        table_parts(s, t->index, out[i].area, sizeof out[i].area, out[i].slot, sizeof out[i].slot, &m);
        snprintf(out[i].missions, sizeof out[i].missions, "%s", m);
        snprintf(out[i].label, sizeof out[i].label, "%s, %s", out[i].area, out[i].slot);
    }
    return s->dt_n;
}

int p2s_droptable_rows(p2s_server *s, int table, int kind, p2s_droprow *out, int max) {
    const struct dt_table *t = table_of(s, table);
    if (!t || kind < 1 || kind > 4) return -1;
    const int n = rows_of(t, kind);
    for (int r = 0; r < n && r < max && out; r++) {
        const uint8_t *b = live_row(s, t, kind, r), *g = game_row(t, kind, r);
        struct dt_patch p;
        p.table = t->index; p.kind = (uint8_t)kind; p.row = (uint16_t)r;
        memcpy(p.bytes, b, (size_t)ROWLEN[kind]);
        out[r].row = r;
        out[r].changed = memcmp(b, g, (size_t)ROWLEN[kind]) != 0;
        row_line(&p, out[r].line, sizeof out[r].line);
        char a[64];
        out[r].name[0] = 0;
        if (kind == K_OWN || kind == K_ENEMY) {
            const char *en = row_enemy(s, t, kind, r);
            snprintf(out[r].name, sizeof out[r].name, "%s", en ? en : "");
        }
        /* the whole row in words, every item by its name (its code when items.txt lacks it) */
        char *w = out[r].what;
        const size_t wc = sizeof out[r].what;
        size_t o = 0;
        if (kind == K_ENEMY) {
            /* the game (0x08ABD8B8) rolls 0-49,999 afresh for each kind in order, and the first whose
             * value is at least its roll wins: the enemy's own item (k1), an item from the area's list
             * (k2), meseta (k3); else nothing. The rares are tried first. */
            const double p1 = kind_chance(g16(b + 2)), p2 = kind_chance(g16(b + 4)), p3 = kind_chance(g16(b + 6));
            o += (size_t)snprintf(w + o, wc - o, "own item %.1f%%, area item %.1f%%, meseta %.1f%% (%u-%u); rares (tried first):",
                                  100 * p1, 100 * (1 - p1) * p2, 100 * (1 - p1) * (1 - p2) * p3, g16(b + 18), g16(b + 20));
            int shown = 0;
            for (int i = 0; i < 5 && o < wc; i++) {
                const uint32_t c = gcode(b + 22 + 4 * i);
                const unsigned v = g16(b + 8 + 2 * i);
                if (!c || !v) continue;
                item_word(s, c, a, sizeof a);
                o += (size_t)snprintf(w + o, wc - o, "%s %s %.2f%%", shown++ ? "," : "", a, 100.0 * v / ROLL);
            }
            if (!shown && o < wc) o += (size_t)snprintf(w + o, wc - o, " none");
        } else if (kind == K_OWN) {
            /* one roll: the first item up to t1, the second up to t2, else the third */
            const unsigned t1 = g16(b + 12), t2 = g16(b + 14);
            const double q1 = kind_chance(t1), q2 = t2 > t1 ? kind_chance(t2) - q1 : 0;
            int shown = 0;
            for (int i = 0; i < 3 && o < wc; i++) {
                const double q = i == 0 ? q1 : i == 1 ? q2 : (1 - q1 - q2 > 0 ? 1 - q1 - q2 : 0);
                if (!gcode(b + 4 * i) || q <= 0) continue;
                item_word(s, gcode(b + 4 * i), a, sizeof a);
                o += (size_t)snprintf(w + o, wc - o, "%s%s %.1f%%", shown++ ? ", " : "", a, 100 * q);
            }
            if (!shown && o < wc) o += (size_t)snprintf(w + o, wc - o, "nothing");
        } else if (kind == K_AREA) {
            /* one roll down the list (0x08ABDAC8): the first row whose number in the enemy's level
             * column (0x08ABDB94: 1-24, 25-49, ... 225+) is at least the roll; the last row takes the
             * rest. So the numbers are running totals: a row's chance is its number minus the one above. */
            static const int LV[11] = { 1, 25, 50, 75, 100, 125, 150, 175, 200, 225, 0 };
            const uint8_t *up = r > 0 ? live_row(s, t, K_AREA, r - 1) : NULL;
            const int last = r == n - 1;
            double ch[10];
            for (int c = 0; c < 10; c++) {
                const unsigned cur = g16(b + 4 + 2 * c), prev = up ? g16(up + 4 + 2 * c) : 0;
                const double hi = last ? 1.0 : kind_chance(cur), lo = up ? kind_chance(prev) : 0;
                ch[c] = hi > lo ? hi - lo : 0;
            }
            item_word(s, gcode(b), a, sizeof a);
            o += (size_t)snprintf(w + o, wc - o, "%s:", a);
            for (int c = 0; c < 10 && o < wc;) {
                int e = c;
                while (e + 1 < 10 && ch[e + 1] > ch[c] - 0.00001 && ch[e + 1] < ch[c] + 0.00001) e++;
                if (c == 0 && e == 9) o += (size_t)snprintf(w + o, wc - o, " %.1f%% at every enemy level", 100 * ch[c]);
                else if (e == 9) o += (size_t)snprintf(w + o, wc - o, "%s %.1f%% (levels %d+)", c ? "," : "", 100 * ch[c], LV[c]);
                else o += (size_t)snprintf(w + o, wc - o, "%s %.1f%% (levels %d-%d)", c ? "," : "", 100 * ch[c], LV[c], LV[e + 1] - 1);
                c = e + 1;
            }
        } else {
            /* 4 kinds of box, each one roll over its 3 items: running totals as in the area list */
            char kinds[4][200];
            for (int v = 0; v < 4; v++) {
                const uint8_t *q = b + 18 * v;
                size_t k = 0;
                double before = 0;
                kinds[v][0] = 0;
                for (int i = 0; i < 3; i++) {
                    const unsigned tv = g16(q + 12 + 2 * i);
                    const double upto = tv ? kind_chance(tv) : before;
                    const double ci = upto > before ? upto - before : 0;
                    if (gcode(q + 4 * i) && ci > 0 && k < sizeof kinds[v]) {
                        item_word(s, gcode(q + 4 * i), a, sizeof a);
                        k += (size_t)snprintf(kinds[v] + k, sizeof kinds[v] - k, "%s%s %.1f%%", k ? ", " : "", a, 100 * ci);
                    }
                    if (upto > before) before = upto;
                }
                if (k < sizeof kinds[v]) snprintf(kinds[v] + k, sizeof kinds[v] - k, "%snothing %.1f%%", k ? ", " : "", 100 * (1 - before));
            }
            if (!strcmp(kinds[0], kinds[1]) && !strcmp(kinds[0], kinds[2]) && !strcmp(kinds[0], kinds[3]))
                o += (size_t)snprintf(w + o, wc - o, "every box kind: %s", kinds[0]);
            else
                for (int v = 0; v < 4 && o < wc; v++) o += (size_t)snprintf(w + o, wc - o, "%sbox kind %d: %s", v ? "; " : "", v + 1, kinds[v]);
        }
    }
    return n;
}

/* Tables named by a word: a number, a-b, "all", or "set N" (all 20 of an area set). */
static int tables_of(p2s_server *s, const char *w, const char *w2, int *lo, int *hi) {
    if (!strcmp(w, "all")) { *lo = 0; *hi = 65535; return 0; }
    if (!strcmp(w, "set")) {
        unsigned n;
        if (num(w2, 34, &n) || !n) return -1;
        *lo = (int)(n - 1) * 20; *hi = *lo + 19;
        return 1;   /* the set's number was a word too */
    }
    unsigned a, b;
    const char *dash = strchr(w, '-');
    if (dash) {
        char x[16];
        snprintf(x, sizeof x, "%.*s", (int)(dash - w), w);
        if (num(x, 65535, &a) || num(dash + 1, 65535, &b) || b < a) return -1;
        *lo = (int)a; *hi = (int)b;
        return 0;
    }
    if (num(w, 65535, &a)) return -1;
    *lo = *hi = (int)a;
    (void)s;
    return 0;
}

static int set_rows(p2s_server *s, const char *by, const char *rest, char *out, size_t cap) {
    char w[40], w2[40], why[200] = "";
    const char *p = word(rest, w, sizeof w);
    const char *after_set = word(p, w2, sizeof w2);
    int lo, hi;
    const int extra = tables_of(s, w, w2, &lo, &hi);
    if (extra < 0) { snprintf(out, cap, "/droptable set <table|a-b|set N|all> <own|enemy|area|object> <row> <field> <values...> (/droptable help)"); return 1; }
    if (extra) p = after_set;
    char tables_word[48];
    snprintf(tables_word, sizeof tables_word, extra ? "set %s" : "%s", extra ? w2 : w);
    p = word(p, w, sizeof w);
    const int kind = kind_of(w);
    unsigned row_lo, row_hi;
    p = word(p, w2, sizeof w2);
    {   /* a row, a-b, or all */
        const char *dash = strchr(w2, '-');
        char x[16];
        int bad = 0;
        if (!strcmp(w2, "all")) { row_lo = 0; row_hi = 65535; }
        else if (dash) { snprintf(x, sizeof x, "%.*s", (int)(dash - w2), w2); bad = num(x, 65535, &row_lo) || num(dash + 1, 65535, &row_hi) || row_hi < row_lo; }
        else { bad = num(w2, 65535, &row_lo); row_hi = row_lo; }
        if (!kind || bad) { snprintf(out, cap, "Not a row: after the table comes the kind (own, enemy, area or object), then the row number as show lists it (or a-b, or all), then the values. Example: 622 enemy 40 kinds 5000 13000 4500."); return 1; }
    }
    const char *row_word = w2;
    char field[24];
    const char *vals = word(p, field, sizeof field);
    int changed = 0, tables = 0, rowsdone = 0;
    for (int i = 0; i < s->dt_n && !why[0]; i++) {
      struct dt_table *t = &s->dt[i];
      if (t->index < lo || t->index > hi) continue;
      int here = 0;
      for (unsigned row = row_lo; row <= row_hi && (int)row < rows_of(t, kind) && !why[0]; row++) {
        if ((kind == K_ENEMY || kind == K_OWN) && row_lo != row_hi && !row_real(t, kind, (int)row)) continue;   /* a range: real enemies only */
        const uint8_t *cur = live_row(s, t, kind, (int)row);
        uint8_t b[72];
        memcpy(b, cur, (size_t)ROWLEN[kind]);
        int rc = 0;
        char v[40];
        const char *q = vals;
        uint32_t c;
        unsigned x;
        if (!strcmp(field, "row") || !field[0]) rc = parse_row(s, kind, vals, cur, b, why, sizeof why);
        else if (kind == K_ENEMY && !strcmp(field, "kinds")) {
            for (int k = 0; k < 3 && !rc; k++) { q = word(q, v, sizeof v); rc = chance(v, &x, why, sizeof why); if (!rc) p16(b + 2 + 2 * k, x); }
        } else if (kind == K_ENEMY && !strcmp(field, "rares")) {
            for (int k = 0; k < 5 && !rc; k++) { q = word(q, v, sizeof v); rc = chance(v, &x, why, sizeof why); if (!rc) p16(b + 8 + 2 * k, x); }
        } else if (kind == K_ENEMY && !strcmp(field, "rareitems")) {
            for (int k = 0; k < 5 && !rc; k++) { q = word(q, v, sizeof v); rc = item(s, v, &c, why, sizeof why); if (!rc) pcode(b + 22 + 4 * k, c); }
        } else if (kind == K_ENEMY && !strcmp(field, "meseta")) {
            unsigned a2, b2;
            q = word(q, v, sizeof v);
            rc = num(v, 65535, &a2);
            q = word(q, v, sizeof v);
            rc = rc || num(v, 65535, &b2) || b2 < a2;
            if (rc) snprintf(why, sizeof why, "meseta <least> <most>, 0-65535");
            else { p16(b + 18, a2); p16(b + 20, b2); }
        } else if ((kind == K_OWN || kind == K_AREA) && !strcmp(field, "items")) {
            const int k3 = kind == K_OWN ? 3 : 1;
            for (int k = 0; k < k3 && !rc; k++) { q = word(q, v, sizeof v); rc = item(s, v, &c, why, sizeof why); if (!rc) pcode(b + 4 * k, c); }
        } else if ((kind == K_OWN || kind == K_AREA) && !strcmp(field, "chances")) {
            const int k3 = kind == K_OWN ? 2 : 10, at = kind == K_OWN ? 12 : 4;
            for (int k = 0; k < k3 && !rc; k++) { q = word(q, v, sizeof v); rc = chance(v, &x, why, sizeof why); if (!rc) p16(b + at + 2 * k, x); }
        } else if (kind == K_OBJECT && (!strcmp(field, "items") || !strcmp(field, "chances"))) {
            unsigned var;
            q = word(q, v, sizeof v);
            if (num(v, 4, &var) || !var) { rc = -1; snprintf(why, sizeof why, "an object's %s: the variant first (1-4)", field); }
            uint8_t *o = b + 18 * (var - 1);
            for (int k = 0; k < 3 && !rc; k++) {
                q = word(q, v, sizeof v);
                if (field[0] == 'i') { rc = item(s, v, &c, why, sizeof why); if (!rc) pcode(o + 4 * k, c); }
                else { rc = chance(v, &x, why, sizeof why); if (!rc) p16(o + 12 + 2 * k, x); }
            }
        } else { rc = -1; snprintf(why, sizeof why, "no field \"%s\" for %s rows (/droptable help)", field, KNAME[kind]); }
        if (rc) break;
        const int was = s->dt_live_n;
        uint8_t before[72];
        memcpy(before, cur, (size_t)ROWLEN[kind]);
        if (put_patch(&s->dt_live, &s->dt_live_n, &s->dt_live_cap, t, kind, (int)row, b)) { snprintf(why, sizeof why, "out of memory"); break; }
        changed += memcmp(before, b, (size_t)ROWLEN[kind]) != 0 || was != s->dt_live_n;
        rowsdone++;
        here = 1;
      }
      tables += here;
    }
    char target[96];
    snprintf(target, sizeof target, "%s %s %s", tables_word, KNAME[kind], row_word);
    if (why[0]) { snprintf(out, cap, "Not changed: %s.", why); admin_audit(s, by, "droptable", target, 0, why); return 1; }
    if (!tables) { snprintf(out, cap, "No such row in those tables (/droptable show)."); return 1; }
    tables_send(s, NULL);
    snprintf(out, cap, "%s %s: %d row%s changed in %d table%s, live for every player now. Not saved: /droptable save keeps it.", KNAME[kind],
             row_word, rowsdone, rowsdone == 1 ? "" : "s", tables, tables == 1 ? "" : "s");
    char d[120];
    snprintf(d, sizeof d, "%s %s (%d tables)", field[0] ? field : "row", vals, tables);
    admin_audit(s, by, "droptable", target, 1, d);
    (void)changed;
    return 0;
}

int p2s_droptable_set(p2s_server *s, const char *by, const char *spec, char *out, size_t cap) { return set_rows(s, by, spec, out, cap) ? -1 : 0; }

int p2s_droptables_save(p2s_server *s, const char *by, char *out, size_t cap) {
    char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
    data_path(s, "droptables.txt", path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { snprintf(out, cap, "Not saved: cannot write %s.", tmp); admin_audit(s, by, "droptable", "save", 0, "cannot write"); return -1; }
    fprintf(f, "# The server's drop table changes (docs/server-admin.md \"Drop tables\"). Written by the server;\n"
               "# rows not here are the game's own. <table> own|enemy|area|object <row> <values>\n");
    for (int i = 0; i < s->dt_live_n; i++) {
        char line[700], label[200];
        p2s_droptable_label(s, s->dt_live[i].table, label, sizeof label);
        row_line(&s->dt_live[i], line, sizeof line);
        const char *en = row_enemy(s, table_of(s, s->dt_live[i].table), s->dt_live[i].kind, s->dt_live[i].row);
        fprintf(f, "# %s%s%s\n%s\n", label, en ? ": " : "", en ? en : "", line);
    }
    const int bad = ferror(f);
    fclose(f);
    remove(path);
    if (bad || rename(tmp, path)) { snprintf(out, cap, "Not saved: cannot write %s.", path); admin_audit(s, by, "droptable", "save", 0, "cannot write"); return -1; }
    free(s->dt_saved);
    s->dt_saved = NULL;
    s->dt_saved_n = s->dt_saved_cap = 0;
    if (s->dt_live_n && (s->dt_saved = malloc((size_t)s->dt_live_n * sizeof *s->dt_saved))) {
        memcpy(s->dt_saved, s->dt_live, (size_t)s->dt_live_n * sizeof *s->dt_saved);
        s->dt_saved_n = s->dt_saved_cap = s->dt_live_n;
    }
    snprintf(out, cap, "Saved: %d changed row%s in droptables.txt; the server starts with them.", s->dt_live_n, s->dt_live_n == 1 ? "" : "s");
    char d[40];
    snprintf(d, sizeof d, "%d rows", s->dt_live_n);
    admin_audit(s, by, "droptable", "save", 1, d);
    return 0;
}

int p2s_droptables_revert(p2s_server *s, const char *by, char *out, size_t cap) {
    load_saved(s);
    tables_send(s, NULL);
    snprintf(out, cap, "Back to the saved drop tables (%d changed rows), live for every player.", s->dt_live_n);
    admin_audit(s, by, "droptable", "revert", 1, "");
    return 0;
}

int p2s_droptable_reset(p2s_server *s, const char *by, const char *which, char *out, size_t cap) {
    char w[40], w2[40];
    const char *p = word(which, w, sizeof w);
    word(p, w2, sizeof w2);
    int lo, hi;
    if (tables_of(s, w, w2, &lo, &hi) < 0) { snprintf(out, cap, "/droptable reset <table|a-b|set N|all>"); return -1; }
    int n = 0;
    for (int i = 0; i < s->dt_live_n;)
        if (s->dt_live[i].table >= lo && s->dt_live[i].table <= hi) { s->dt_live[i] = s->dt_live[--s->dt_live_n]; n++; }
        else i++;
    tables_send(s, NULL);
    snprintf(out, cap, "%d changed row%s back to the game's own, live. Not saved: /droptable save keeps it.", n, n == 1 ? "" : "s");
    admin_audit(s, by, "droptable", which, 1, "reset to the game's");
    return 0;
}

/* `want` in `text`, case aside */
static int has_text(const char *text, const char *want) {
    const size_t n = strlen(want);
    for (; *text; text++) {
        size_t k = 0;
        while (k < n && text[k] && tolower((unsigned char)text[k]) == tolower((unsigned char)want[k])) k++;
        if (k == n) return 1;
    }
    return !n;
}

static int show(p2s_server *s, int brief, const char *rest, char *out, size_t cap) {
    char w[40], w2[40];
    const char *p = word(rest, w, sizeof w);
    unsigned ti;
    if (num(w, 65535, &ti) || !table_of(s, (int)ti)) { snprintf(out, cap, "/droptable show <table> [own|enemy|area|object] [row] (/droptable list)"); return 1; }
    p = word(p, w, sizeof w);
    int kind = w[0] ? kind_of(w) : K_ENEMY;
    word(p, w2, sizeof w2);
    unsigned only;
    const int one = !num(w2, 65535, &only);
    if (!kind) { snprintf(out, cap, "own, enemy, area or object"); return 1; }
    static p2s_droprow rows[512];
    const int n = p2s_droptable_rows(s, (int)ti, kind, rows, 512);
    char label[200];
    p2s_droptable_label(s, (int)ti, label, sizeof label);
    size_t o = (size_t)snprintf(out, cap, "Table %u (%s), %s rows: %d", ti, label, KNAME[kind], n);
    int shown = 0;
    for (int r = 0; r < n && r < 512 && o + 200 < cap; r++) {
        if (one && r != (int)only) continue;
        if (!one && kind <= K_ENEMY && !rows[r].name[0]) continue;   /* types with no enemy */
        if (brief && shown >= 3) { o += (size_t)snprintf(out + o, cap - o, " ..."); break; }
        o += (size_t)snprintf(out + o, cap - o, brief ? "; %d %s%s: %s" : "\n  %3d %-18s%s %s\n      %s", r, rows[r].name,
                              rows[r].changed ? " *" : "", rows[r].what, rows[r].line);
        shown++;
    }
    return 0;
}

int droptables_command(p2s_server *s, const char *by, int brief, const char *rest, char *out, size_t cap) {
    char w[24];
    const char *p = word(rest, w, sizeof w);
    if (!s->dt_n) {
        snprintf(out, cap, "No drop tables: droptables_game.bin is not in the data folder (make it from your disc: docs/server-admin.md, \"The game's data\").");
        return 1;
    }
    if (!w[0] || !strcmp(w, "help")) {
        snprintf(out, cap, "/droptable areas | list [search] | show <table> [own|enemy|area|object] [row] | set <tables> <kind> <row> <field> <values> |"
                           " reset <tables> | save | revert. Tables: a number, a-b, set N (its 20), all. Fields: enemy kinds own area meseta (each 0-50000, tried in that order),"
                           " rares r1-r5, rareitems c1-c5, meseta least most; own items c1 c2 c3, chances t1 t2; area items c, chances t1-t10;"
                           " object items|chances <variant 1-4> x3; or row <all values>. Chances are out of 50000. %d tables, %d changed rows live.",
                 s->dt_n, s->dt_live_n);
        return 0;
    }
    if (!strcmp(w, "list")) {
        /* the search: the rest of the line, quotes aside ("undersea ruins", "set 3") */
        char f[80];
        while (*p == ' ' || *p == '\t') p++;
        snprintf(f, sizeof f, "%s", *p == '"' ? p + 1 : p);
        for (size_t e = strlen(f); e && (f[e - 1] == '"' || f[e - 1] == ' ' || f[e - 1] == '\r' || f[e - 1] == '\n'); ) f[--e] = 0;
        size_t o = (size_t)snprintf(out, cap, "%d drop tables (the game picks one by the area's set, the player's level and type):", s->dt_n);
        int shown = 0;
        for (int i = 0; i < s->dt_n && o + 120 < cap; i++) {
            char label[200];
            p2s_droptable_label(s, s->dt[i].index, label, sizeof label);
            int ch = 0;
            for (int k = 0; k < s->dt_live_n; k++) ch += s->dt_live[k].table == s->dt[i].index;
            /* a search finds the label, any of the area's missions, or "set N" */
            char hay[1000], area[160], slot[48];
            const char *m;
            table_parts(s, s->dt[i].index, area, sizeof area, slot, sizeof slot, &m);
            snprintf(hay, sizeof hay, "%s | set %d | %s", label, s->dt[i].index < 680 ? s->dt[i].index / 20 + 1 : 0, m);
            if (f[0] && !has_text(hay, f) && !(ch && !strcmp(f, "changed"))) continue;
            if (shown++ >= (brief ? 4 : 60)) { o += (size_t)snprintf(out + o, cap - o, brief ? " ..." : "\n  ... (search to narrow: /droptable list \"undersea\", \"set 3\", changed; /droptable areas)"); break; }
            o += (size_t)snprintf(out + o, cap - o, brief ? " %d %s;" : "\n  %3d  %s%s", s->dt[i].index, label, ch ? " (changed)" : "");
        }
        return 0;
    }
    if (!strcmp(w, "areas")) {
        size_t o = (size_t)snprintf(out, cap, "The areas (each set's 20 tables: levels 1-99, 100-199, 200+ and two special, x Hunter, Ranger, Force, Vanguard):");
        for (int k = 0; k < 34 && o + 80 < cap; k++) {
            char area[160], slot[48];
            const char *m;
            table_parts(s, k * 20, area, sizeof area, slot, sizeof slot, &m);
            if (brief) o += (size_t)snprintf(out + o, cap - o, " %d %s;", k + 1, area);
            else o += (size_t)snprintf(out + o, cap - o, "\n  set %2d, tables %3d-%3d: %s", k + 1, k * 20, k * 20 + 19, area);
            if (!brief && m[0] && o + 80 < cap) o += (size_t)snprintf(out + o, cap - o, "\n      missions: %.*s", (int)(cap - o - 60 < 600 ? cap - o - 60 : 600), m);
        }
        if (!brief && o + 120 < cap) o += (size_t)snprintf(out + o, cap - o, "\n  tables 680-709: the game's made-up missions, by field 1-10 and level (levels 1-99, 100-199, 200+)");
        if (!s->dt_areas && o + 120 < cap) snprintf(out + o, cap - o, "\n  (no areas.txt: make the game's data from your disc again to name the sets)");
        return 0;
    }
    if (!strcmp(w, "show")) return show(s, brief, p, out, cap);
    if (!strcmp(w, "set")) return set_rows(s, by, p, out, cap);
    if (!strcmp(w, "reset")) return p2s_droptable_reset(s, by, p, out, cap) ? 1 : 0;
    if (!strcmp(w, "save")) return p2s_droptables_save(s, by, out, cap) ? 1 : 0;
    if (!strcmp(w, "revert")) return p2s_droptables_revert(s, by, out, cap) ? 1 : 0;
    snprintf(out, cap, "/droptable help lists what it does.");
    return 1;
}

/* The game's tables read again (made again from the disc): the live and saved changes stay, as
 * they are rows over the game's own. */
void droptables_reload_game(p2s_server *s) {
    for (int i = 0; i < s->dt_n; i++) free(s->dt[i].data);
    free(s->dt);
    free(s->dt_enemies);
    free(s->dt_areas);
    s->dt = NULL; s->dt_enemies = NULL; s->dt_areas = NULL;
    s->dt_n = s->dt_enemy_n = 0;
    load_game(s);
}
