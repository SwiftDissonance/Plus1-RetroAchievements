/* host/saves.c: the save folders of an earlier install (next to psp2i.exe) copied onto the
 * port's memory stick, never over a newer save, with a backup before the port's copy is
 * replaced. Runs in a folder of its own under the current directory. */

#include "saves.h"

#include <psprecomp/hle.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#  include <direct.h>
#  include <process.h>
#  include <sys/utime.h>
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  define mkdir1(p) _mkdir(p)
#  define getpid _getpid
#  define utime _utime
#  define utimbuf _utimbuf
#else
#  include <dirent.h>
#  include <unistd.h>
#  include <utime.h>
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

static void put(const char *dir, const char *name, const char *text, time_t mtime) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (f) { fputs(text, f); fclose(f); }
    struct utimbuf t = { mtime, mtime };
    utime(p, &t);
}

static int has(const char *dir, const char *name, const char *text) {
    char p[1100], b[256] = "";
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    const size_t n = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    b[n] = '\0';
    return !strcmp(b, text);
}

static int count_dirs(const char *dir, char *first, size_t cap) {
    int n = 0;
    first[0] = '\0';
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        if (!n++) snprintf(first, cap, "%s", fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (!n++) snprintf(first, cap, "%s", e->d_name);
    }
    if (d) closedir(d);
#endif
    return n;
}

int main(void) {
    char root[256], game[300], sd[300], old[400], mine[400], bk[400], first[128];
    snprintf(root, sizeof root, "test_saves_import_%lu_%lu", (unsigned long)time(NULL), (unsigned long)getpid());
    snprintf(game, sizeof game, "%s/game", root);
    snprintf(sd, sizeof sd, "%s/ms/PSP/SAVEDATA", root);
    snprintf(bk, sizeof bk, "%s/ms/PSP/SAVEDATA_BACKUP", root);
    snprintf(old, sizeof old, "%s/NPJH50332", game);
    snprintf(mine, sizeof mine, "%s/NPJH50332", sd);
    mkdirs(old);
    mkdirs(sd);
    psp_io_set_root(root);
    const time_t t0 = time(NULL) - 3600;

    put(old, "PARAM.SFO", "sfo A", t0);
    put(old, "SAVEDATA.BIN", "data A", t0);
    char other[400];
    snprintf(other, sizeof other, "%s/NPJH50332.encrypted-backup", game);
    mkdirs(other);
    put(other, "PARAM.SFO", "not a save folder", t0);
    snprintf(other, sizeof other, "%s/ULUS10529", game);
    mkdirs(other);
    put(other, "PARAM.SFO", "another game", t0);
    snprintf(other, sizeof other, "%s/NPJH50332DLC", game);
    mkdirs(other);
    put(other, "README.TXT", "no PARAM.SFO", t0);

    CHECK(saves_import(game, sd) == 1, "the port has no save: the old one is copied in");
    CHECK(has(mine, "PARAM.SFO", "sfo A") && has(mine, "SAVEDATA.BIN", "data A"), "with its files");
    CHECK(has(old, "SAVEDATA.BIN", "data A"), "the old folder is kept as it is");
    CHECK(count_dirs(sd, first, sizeof first) == 1, "only NPJH50332 itself (%d folders, %s)", count_dirs(sd, first, sizeof first), first);

    CHECK(saves_import(game, sd) == 0, "again: the same, nothing copied");

    put(mine, "SAVEDATA.BIN", "data B (played in the port)", time(NULL));
    CHECK(saves_import(game, sd) == 0, "the port's save is newer: nothing copied");
    CHECK(has(mine, "SAVEDATA.BIN", "data B (played in the port)"), "the port's newer save is left as it is");
    CHECK(count_dirs(bk, first, sizeof first) == 0, "no backup");

    put(old, "SAVEDATA.BIN", "data C (played in the old install)", time(NULL) + 120);
    put(old, "PARAM.SFO", "sfo C", time(NULL) + 120);
    CHECK(saves_import(game, sd) == 1, "the old one is newer: copied in");
    CHECK(has(mine, "SAVEDATA.BIN", "data C (played in the old install)") && has(mine, "PARAM.SFO", "sfo C"), "with its files");
    CHECK(count_dirs(bk, first, sizeof first) == 1, "after a backup of the port's copy");
    char b1[600];
    snprintf(b1, sizeof b1, "%s/%s", bk, first);
    CHECK(has(b1, "SAVEDATA.BIN", "data B (played in the port)") && has(b1, "PARAM.SFO", "sfo A"),
          "the backup holds the port's earlier save (%s)", first);
    CHECK(!strncmp(first, "NPJH50332_", 10), "named after the save (%s)", first);
    CHECK(saves_import(game, sd) == 0, "and then nothing more to copy");

    if (failures) { printf("test_saves_import: %d of %d checks failed (files in %s)\n", failures, checks, root); return 1; }
    printf("test_saves_import: all %d checks passed (files in %s)\n", checks, root);
    return 0;
}
