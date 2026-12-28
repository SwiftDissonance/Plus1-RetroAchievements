/* infinityplus1-gamedata: the game's data from a PSP2i disc image, for the server and for us.
 *
 *   infinityplus1-gamedata unpack <disc.iso> <folder>     every archive file, unpacked, as
 *                                                         NNNNN.<type>/<name> (a research aid)
 *   infinityplus1-gamedata data <disc.iso> <data folder>   everything the server reads from the disc
 *   infinityplus1-gamedata items <disc.iso> <items.txt>    the item names (the server's data folder)
 *   infinityplus1-gamedata areas <disc.iso>                the drop tables' area sets and their names
 *   infinityplus1-gamedata list <disc.iso>                 every file (nested ones too) and its size
 *   infinityplus1-gamedata find <disc.iso> <text>          which files hold a text (ASCII or UTF-16)
 *
 * What it writes is the game's: keep it out of git.
 *
 * MIT License (see LICENSE at the repository root).
 */
#include "psp2i_gamedata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir(p) mkdir(p, 0755)
#endif

static void write_files(const p2g_file *f, const char *path, int depth) {
    make_dir(path);
    for (int k = 0; k < f->nfiles; k++) {
        char fp[1200];
        snprintf(fp, sizeof fp, "%s/%s", path, f->files[k].name[0] ? f->files[k].name : "unnamed");
        const uint8_t *b = f->data + f->files[k].off;
        const size_t n = f->files[k].size;
        p2g_file in;
        char err[160];
        if (depth < 4 && n >= 64 && !memcmp(b, "NMLL", 4) && !p2g_unpack(b, n, &in, err, sizeof err)) {
            char dp[1210];
            snprintf(dp, sizeof dp, "%s.d", fp);
            write_files(&in, dp, depth + 1);
            p2g_file_free(&in);
        }
        FILE *o = fopen(fp, "wb");
        if (o) { fwrite(b, 1, n, o); fclose(o); }
    }
    if (!f->nfiles) {
        char fp[1200];
        snprintf(fp, sizeof fp, "%s/whole.bin", path);
        FILE *o = fopen(fp, "wb");
        if (o) { fwrite(f->data, 1, f->len, o); fclose(o); }
    }
}

static int cmd_unpack(const char *iso, const char *dir) {
    char err[256];
    p2g_disc *d = p2g_open(iso, err, sizeof err);
    if (!d) { fprintf(stderr, "%s\n", err); return 1; }
    make_dir(dir);
    int ok = 0, bad = 0;
    for (int i = 0; i < p2g_count(d); i++) {
        p2g_file f;
        if (p2g_read(d, i, &f, err, sizeof err)) { fprintf(stderr, "%s\n", err); bad++; continue; }
        char path[1024];
        snprintf(path, sizeof path, "%s/%05d.%s", dir, i, f.kind[0] ? f.kind : "bin");
        write_files(&f, path, 0);
        ok++;
        p2g_file_free(&f);
    }
    p2g_close(d);
    printf("%d files unpacked, %d not\n", ok, bad);
    return bad ? 1 : 0;
}

static int g_shape;

/* Search every file (nested ones too) for a text, as ASCII and as UTF-16. */
static void find_in(const p2g_file *f, const char *where, const char *text, int depth) {
    const size_t tl = strlen(text);
    uint8_t w[256];
    for (size_t i = 0; i < tl && i < 128; i++) { w[2 * i] = (uint8_t)text[i]; w[2 * i + 1] = 0; }
    for (int k = 0; k < f->nfiles; k++) {
        const uint8_t *b = f->data + f->files[k].off;
        const size_t n = f->files[k].size;
        for (size_t i = 0; i + tl <= n; i++) {
            if (!memcmp(b + i, text, tl)) { printf("%s/%s +0x%zx ascii\n", where, f->files[k].name, i); break; }
            if (i + 2 * tl <= n && !memcmp(b + i, w, 2 * tl)) { printf("%s/%s +0x%zx utf16\n", where, f->files[k].name, i); break; }
            if (g_shape && tl >= 5) {   /* the same spacing between letters, in any 8- or 16-bit code */
                size_t j = 1;
                for (; j < tl && (uint8_t)(b[i + j] - b[i]) == (uint8_t)(text[j] - text[0]); j++) {}
                if (j == tl && b[i] != (uint8_t)text[0]) { printf("%s/%s +0x%zx shape8 (%02x)\n", where, f->files[k].name, i, b[i]); break; }
                if (i + 2 * tl <= n) {
                    const unsigned c0 = b[i] | b[i + 1] << 8;
                    for (j = 1; j < tl && (uint16_t)((b[i + 2 * j] | b[i + 2 * j + 1] << 8) - c0) == (uint16_t)(text[j] - text[0]); j++) {}
                    if (j == tl && c0 != (uint8_t)text[0]) { printf("%s/%s +0x%zx shape16 (%04x)\n", where, f->files[k].name, i, c0); break; }
                }
            }
        }
        p2g_file in;
        char err[160];
        if (depth < 4 && n >= 64 && !memcmp(b, "NMLL", 4) && !p2g_unpack(b, n, &in, err, sizeof err)) {
            char sub[600];
            snprintf(sub, sizeof sub, "%s/%s", where, f->files[k].name);
            find_in(&in, sub, text, depth + 1);
            p2g_file_free(&in);
        }
    }
}

static int cmd_find(const char *iso, const char *text) {
    char err[256];
    p2g_disc *d = p2g_open(iso, err, sizeof err);
    if (!d) { fprintf(stderr, "%s\n", err); return 1; }
    for (int i = 0; i < p2g_count(d); i++) {
        p2g_file f;
        if (p2g_read(d, i, &f, err, sizeof err)) continue;
        char where[64];
        snprintf(where, sizeof where, "%05d", i);
        find_in(&f, where, text, 0);
        p2g_file_free(&f);
    }
    p2g_close(d);
    return 0;
}

/* Every file's name and size, nested ones too. */
static void list_in(const p2g_file *f, const char *where, int depth) {
    for (int k = 0; k < f->nfiles; k++) {
        printf("%s/%s %u\n", where, f->files[k].name, f->files[k].size);
        const uint8_t *b = f->data + f->files[k].off;
        p2g_file in;
        char err[160];
        if (depth < 4 && f->files[k].size >= 64 && !memcmp(b, "NMLL", 4) && !p2g_unpack(b, f->files[k].size, &in, err, sizeof err)) {
            char sub[600];
            snprintf(sub, sizeof sub, "%s/%s", where, f->files[k].name);
            list_in(&in, sub, depth + 1);
            p2g_file_free(&in);
        }
    }
}

static int cmd_list(const char *iso) {
    char err[256];
    p2g_disc *d = p2g_open(iso, err, sizeof err);
    if (!d) { fprintf(stderr, "%s\n", err); return 1; }
    for (int i = 0; i < p2g_count(d); i++) {
        p2g_file f;
        if (p2g_read(d, i, &f, err, sizeof err)) continue;
        char where[64];
        snprintf(where, sizeof where, "%05d@%llx", i, (unsigned long long)p2g_offset(d, i));
        list_in(&f, where, 0);
        p2g_file_free(&f);
    }
    p2g_close(d);
    return 0;
}

/* items.txt: one item a line, code TAB category TAB name [TAB visiphone] (docs/server-admin.md). */
static int cmd_items(const char *iso, const char *out) {
    char err[256];
    const int n = p2g_write_items(iso, out, err, sizeof err);
    if (n < 0) { fprintf(stderr, "%s\n", err); return 1; }
    printf("%d items in %s\n", n, out);
    return 0;
}

static int g_tab_seen, g_tab_known;
static void see_table(void *ctx, const p2g_drop_table *t) {
    (void)ctx;
    g_tab_seen++;
    for (int k = 0; k < t->e_n; k++) {
        const uint8_t *r = t->e_rows + 42 * k;
        if (r[0] == k && (r[2] | r[3] << 8) == 5000 && (r[6] | r[7] << 8) == 13000 && (r[8] | r[9] << 8) == 4500) { g_tab_known++; break; }
    }
    if (t->index < 3 || t->index == 709) printf("table %d: %d enemies, %d area items, %d objects\n", t->index, t->e_n, t->a_n, t->o_n);
}
static int cmd_tables(const char *iso) {
    char err[256], names[256][32];
    p2g_disc *d = p2g_open(iso, err, sizeof err);
    if (!d) { fprintf(stderr, "%s\n", err); return 1; }
    const int n = p2g_droptables(d, see_table, NULL, err, sizeof err);
    const int en = p2g_enemy_names(d, names, 256, err, sizeof err);
    p2g_close(d);
    printf("%d tables (%d with the known row 5000/5000/13000, rares 4500...); %d enemy names (146: %s)\n", n, g_tab_known, en,
           en > 146 ? names[146] : "?");
    return n < 0;
}

static void show_area(void *ctx, const p2g_area *a) {
    (void)ctx;
    printf("set %2d (tables %d-%d), %d quests: %s\n    %s\n", a->set + 1, a->set * 20, a->set * 20 + 19, a->quests,
           a->fields[0] ? a->fields : "(no field name)", a->missions[0] ? a->missions : "(no missions)");
}
static int cmd_areas(const char *iso) {
    char err[256];
    p2g_disc *d = p2g_open(iso, err, sizeof err);
    if (!d) { fprintf(stderr, "%s\n", err); return 1; }
    const int n = p2g_area_names(d, show_area, NULL, err, sizeof err);
    p2g_close(d);
    if (n < 0) { fprintf(stderr, "%s\n", err); return 1; }
    printf("%d quests placed\n", n);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "unpack")) return cmd_unpack(argv[2], argv[3]);
    if (argc == 3 && !strcmp(argv[1], "list")) return cmd_list(argv[2]);
    if (argc == 3 && !strcmp(argv[1], "tables")) return cmd_tables(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "items")) return cmd_items(argv[2], argv[3]);
    if (argc == 3 && !strcmp(argv[1], "areas")) return cmd_areas(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "data")) {   /* everything the server reads from the disc, into its data folder */
        char err[256], items[1100];
        snprintf(items, sizeof items, "%s/items.txt", argv[3]);
        const int ni = p2g_write_items(argv[2], items, err, sizeof err);
        if (ni < 0) { fprintf(stderr, "%s\n", err); return 1; }
        const int nt = p2g_write_droptables(argv[2], argv[3], err, sizeof err);
        if (nt < 0) { fprintf(stderr, "%s\n", err); return 1; }
        printf("%d item names, %d drop tables, the enemy and area names in %s\n", ni, nt, argv[3]);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "find")) return cmd_find(argv[2], argv[3]);
    if (argc == 4 && !strcmp(argv[1], "findshape")) { g_shape = 1; return cmd_find(argv[2], argv[3]); }
    if (argc == 4 && !strcmp(argv[1], "findhex")) {   /* bytes as hex digits: a text in the game's own code */
        static char raw[256];
        size_t n = 0;
        for (const char *p = argv[3]; p[0] && p[1] && n < sizeof raw - 1; p += 2) { unsigned v; if (sscanf(p, "%2x", &v) != 1) break; raw[n++] = (char)v; }
        raw[n] = 0;
        return cmd_find(argv[2], raw);
    }
    fprintf(stderr, "usage: infinityplus1-gamedata unpack <disc.iso> <folder>\n");
    return 2;
}
