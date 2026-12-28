/* test_steam_shortcuts: "Add to Steam" (installer/steam_shortcuts.c) against test shortcuts.vdf
 * files made here byte by byte (Steam is not needed). Linux only.
 *
 * MIT License (see LICENSE at the repository root). */
#include "steam_shortcuts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint8_t b[8192]; size_t n; } buf;
static void b_raw(buf *x, const void *p, size_t k) { memcpy(x->b + x->n, p, k); x->n += k; }
static void b_byte(buf *x, int c) { x->b[x->n++] = (uint8_t)c; }
static void b_key(buf *x, int t, const char *k) { b_byte(x, t); b_raw(x, k, strlen(k) + 1); }
static void b_str(buf *x, const char *k, const char *v) { b_key(x, 1, k); b_raw(x, v, strlen(v) + 1); }
static void b_int(buf *x, const char *k, uint32_t v) { b_key(x, 2, k); const uint8_t c[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; b_raw(x, c, 4); }

/* A file as current Steam might write it: two entries, an appid field, tags with items. */
static void sample(buf *x) {
    x->n = 0;
    b_key(x, 0, "shortcuts");
    b_key(x, 0, "0");
    b_int(x, "appid", 0x8A1B2C3Du);
    b_str(x, "AppName", "Some Emulator");
    b_str(x, "Exe", "\"/home/deck/emu/emu\"");
    b_str(x, "StartDir", "\"/home/deck/emu/\"");
    b_str(x, "icon", "");
    b_str(x, "LaunchOptions", "-f");
    b_int(x, "IsHidden", 0);
    b_int(x, "AllowOverlay", 1);
    b_key(x, 0, "tags");
    b_str(x, "0", "favorite");
    b_byte(x, 8);
    b_byte(x, 8);
    b_key(x, 0, "1");
    b_str(x, "AppName", "Another");
    b_str(x, "Exe", "\"/opt/another\"");
    b_byte(x, 8);
    b_byte(x, 8);   /* shortcuts */
    b_byte(x, 8);   /* root */
}

/* Where a string (key or value) starts in b, from `from`: offset, or -1. */
static long find(const uint8_t *b, size_t n, const char *s, size_t from) {
    const size_t k = strlen(s);
    for (size_t i = from; i + k <= n; i++) if (!memcmp(b + i, s, k)) return (long)i;
    return -1;
}

static int write_bytes(const char *p, const void *b, size_t n) {
    FILE *f = fopen(p, "wb");
    if (!f) return -1;
    fwrite(b, 1, n, f);
    return fclose(f);
}
static size_t read_bytes(const char *p, uint8_t *b, size_t cap) {
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    const size_t n = fread(b, 1, cap, f);
    fclose(f);
    return n;
}

int main(void) {
    char why[300];
    uint8_t *out;
    size_t on;

    /* the CRC: the standard check value of CRC-32 ("123456789" -> CBF43926; its top bit is set already) */
    CHECK(steam_shortcut_appid("123456789", "") == 0xCBF43926u, "CRC-32 check value (%08X)", steam_shortcut_appid("123456789", ""));
    CHECK(steam_shortcut_appid("\"/a\"", "x") & 0x80000000u, "the id has its top bit set");

    /* 1. no file yet: the documented fields */
    int r = steam_shortcuts_add_mem(NULL, 0, "InfinityPlus1", "/home/deck/Games/InfinityPlus1/InfinityPlus1",
                                    "/home/deck/Games/InfinityPlus1", "/home/deck/Games/InfinityPlus1/icon.png", &out, &on, why, sizeof why);
    CHECK(r == 1 && out, "a new file (%d %s)", r, r < 0 ? why : "");
    if (r == 1) {
        CHECK(out[0] == 0 && !memcmp(out + 1, "shortcuts", 10), "it starts with the shortcuts map");
        CHECK(on >= 3 && out[on - 1] == 8 && out[on - 2] == 8 && out[on - 3] == 8, "it ends: entry, shortcuts and root end markers");
        CHECK(find(out, on, "\"/home/deck/Games/InfinityPlus1/InfinityPlus1\"", 0) > 0, "exe stored quoted");
        CHECK(find(out, on, "appname", 0) > 0 && find(out, on, "AllowOverlay", 0) > 0, "the documented field names");
        /* adding again: already there */
        uint8_t *o2;
        size_t n2;
        CHECK(steam_shortcuts_add_mem(out, on, "InfinityPlus1", "/home/deck/Games/InfinityPlus1/InfinityPlus1", "/x", "", &o2, &n2, why, sizeof why) == 0,
              "the same program again: not added");
        free(out);
    }

    /* 2. the round trip: existing entries kept byte for byte, the new one inserted before the end */
    buf s;
    sample(&s);
    r = steam_shortcuts_add_mem(s.b, s.n, "InfinityPlus1", "/home/deck/Games/InfinityPlus1/InfinityPlus1", "/home/deck/Games/InfinityPlus1",
                                "", &out, &on, why, sizeof why);
    CHECK(r == 1, "added to a file with two entries (%d %s)", r, r < 0 ? why : "");
    if (r == 1) {
        const size_t keep = s.n - 2;   /* everything before the shortcuts end marker */
        CHECK(on > s.n && !memcmp(out, s.b, keep), "every byte before the insertion is the original's");
        CHECK(!memcmp(out + on - 2, s.b + s.n - 2, 2), "the two end markers stay last");
        const long e = find(out, on, "2", keep - 0);
        CHECK(out[keep] == 0 && e == (long)keep + 1 && out[keep + 2] == 0, "the new entry is numbered 2");
        CHECK(find(out, on, "appid", keep) > 0 && find(out, on, "AppName", keep) > 0 && find(out, on, "Exe", keep) > 0,
              "the new entry copies the first entry's field names (appid, AppName, Exe)");
        CHECK(find(out, on, "appname", keep) < 0, "and not the documented spelling");
        const long a = find(out, on, "appid", keep);
        uint32_t id = 0;
        if (a > 0) memcpy(&id, out + a + 6, 4);
        CHECK(id == steam_shortcut_appid("\"/home/deck/Games/InfinityPlus1/InfinityPlus1\"", "InfinityPlus1"), "its appid is the computed one");
        CHECK(find(out, on, "favorite", 0) > 0 && find(out, on, "favorite", keep) < 0, "the existing tags stay, the new entry's are empty");
        /* the round trip once more: still kept */
        uint8_t *o3;
        size_t n3;
        CHECK(steam_shortcuts_add_mem(out, on, "Other", "/opt/other", "/opt", "", &o3, &n3, why, sizeof why) == 1 && !memcmp(o3, out, on - 2),
              "a second addition keeps the first one's bytes too");
        free(o3);
        free(out);
    }
    /* duplicates by the program, quoted or not */
    CHECK(steam_shortcuts_add_mem(s.b, s.n, "Emu", "/home/deck/emu/emu", "/x", "", &out, &on, why, sizeof why) == 0, "an existing program: not added");

    /* 3. what we do not understand is left alone */
    buf bad = s;
    bad.b[1 + 10 + 1 + 2] = 0x07;   /* the first field's type byte -> a 64-bit value we do not read */
    CHECK(steam_shortcuts_add_mem(bad.b, bad.n, "X", "/x", "/", "", &out, &on, why, sizeof why) == -1 && !out, "an unknown type: refused (%s)", why);
    CHECK(steam_shortcuts_add_mem((const uint8_t *)"\x01nope\0", 6, "X", "/x", "/", "", &out, &on, why, sizeof why) == -1, "not a shortcuts file: refused");

    /* 4. the file: backed up first, written whole */
    char dir[] = "/tmp/plus1_vdf_XXXXXX";
    if (!mkdtemp(dir)) { printf("no temp folder\n"); return 1; }
    char vdf[512], cmd[600];
    snprintf(vdf, sizeof vdf, "%s/shortcuts.vdf", dir);
    write_bytes(vdf, s.b, s.n);
    r = steam_shortcuts_add_file(vdf, "InfinityPlus1", "/g/InfinityPlus1", "/g", "", why, sizeof why);
    CHECK(r == 1, "the file: added (%s)", r < 0 ? why : "");
    uint8_t got[8192];
    const size_t gn = read_bytes(vdf, got, sizeof got);
    CHECK(gn > s.n && !memcmp(got, s.b, s.n - 2), "the file keeps its bytes");
    int backups = 0;
    snprintf(cmd, sizeof cmd, "ls %s | grep -c plus1-backup", dir);
    FILE *pp = popen(cmd, "r");
    if (pp) { if (fscanf(pp, "%d", &backups) != 1) backups = 0; pclose(pp); }
    CHECK(backups == 1, "one backup (%d)", backups);
    snprintf(cmd, sizeof cmd, "cmp -s %s/shortcuts.vdf.plus1-backup-* /dev/stdin", dir);
    pp = popen(cmd, "w");
    if (pp) { fwrite(s.b, 1, s.n, pp); CHECK(pclose(pp) == 0, "the backup is the original, byte for byte"); }
    CHECK(steam_shortcuts_add_file(vdf, "InfinityPlus1", "/g/InfinityPlus1", "/g", "", why, sizeof why) == 0, "the file again: already there");
    snprintf(cmd, sizeof cmd, "ls %s | grep -c plus1-backup", dir);
    pp = popen(cmd, "r");
    if (pp) { if (fscanf(pp, "%d", &backups) != 1) backups = 0; pclose(pp); }
    CHECK(backups == 1, "no backup when nothing changes (%d)", backups);

    /* 5. the accounts: each config folder once, through Steam's usual links; 0 is not an account */
    char home[600];
    snprintf(home, sizeof home, "%s/home", dir);
    snprintf(cmd, sizeof cmd, "mkdir -p %s/.local/share/Steam/userdata/1111/config %s/.local/share/Steam/userdata/2222/config "
                              "%s/.local/share/Steam/userdata/0/config %s/.local/share/Steam/userdata/3333 %s/.steam && "
                              "ln -s %s/.local/share/Steam %s/.steam/steam", home, home, home, home, home, home, home);
    CHECK(system(cmd) == 0, "a test home");
    char dirs[8][1024];
    const int nd = steam_config_dirs(home, dirs, 8);
    CHECK(nd == 2, "two accounts with a config folder, each once (%d)", nd);

    snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd) != 0) printf("(could not remove %s)\n", dir);
    printf("test_steam_shortcuts: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
