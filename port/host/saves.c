#include "saves.h"
#include "gamelog.h"
#include "notice.h"

#include <psprecomp/hle.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#  define host_mkdir(p) _mkdir(p)
#else
#  include <dirent.h>
#  define host_mkdir(p) mkdir(p, 0777)
#endif

#define GAME_ID "NPJH50332"

static void say(const char *fmt, ...) {
    char line[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", line);
#ifndef PSP2I_SAVES_TEST
    gamelog_note("%s", line);
#endif
}

static void tell_user(const char *fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    notice_post(line, 10000);
}

/* Up to `max` names of the regular files (want_dirs 0) or folders (1) in `dir`. */
static int list_dir(const char *dir, int want_dirs, char (*names)[64], int max) {
    int n = 0;
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        const int is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (is_dir != want_dirs || fd.cFileName[0] == '.' || strlen(fd.cFileName) >= 64) continue;
        if (n < max) snprintf(names[n++], 64, "%s", fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char p[1400];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (e->d_name[0] == '.' || strlen(e->d_name) >= 64 || stat(p, &st) != 0) continue;
        if ((S_ISDIR(st.st_mode) ? 1 : 0) != want_dirs || (!want_dirs && !S_ISREG(st.st_mode))) continue;
        if (n < max) snprintf(names[n++], 64, "%s", e->d_name);
    }
    closedir(d);
#endif
    return n;
}

static int file_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && !(st.st_mode & S_IFDIR);
}

/* The newest change time of the folder's files (0: no files). */
static time_t newest(const char *dir) {
    char names[32][64];
    const int n = list_dir(dir, 0, names, 32);
    time_t t = 0;
    for (int i = 0; i < n; i++) {
        char p[1200];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        if (stat(p, &st) == 0 && st.st_mtime > t) t = st.st_mtime;
    }
    return t;
}

static uint8_t *slurp(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    rewind(f);
    uint8_t *b = (uint8_t *)malloc(*len > 0 ? (size_t)*len : 1);
    if (b && *len > 0 && fread(b, 1, (size_t)*len, f) != (size_t)*len) { free(b); b = NULL; }
    fclose(f);
    return b;
}

static int copy_one(const char *a, const char *b) {
    long n = 0;
    uint8_t *d = slurp(a, &n);
    if (!d) return -1;
    FILE *f = fopen(b, "wb");
    int ok = f && fwrite(d, 1, (size_t)n, f) == (size_t)n;
    if (f && fclose(f) != 0) ok = 0;
    free(d);
    return ok ? 0 : -1;
}

/* Every file of `a` is in `b` with the same bytes. */
static int same_files(const char *a, const char *b) {
    char names[32][64];
    const int n = list_dir(a, 0, names, 32);
    for (int i = 0; i < n; i++) {
        char pa[1200], pb[1200];
        snprintf(pa, sizeof pa, "%s/%s", a, names[i]);
        snprintf(pb, sizeof pb, "%s/%s", b, names[i]);
        long la = 0, lb = 0;
        uint8_t *x = slurp(pa, &la), *y = slurp(pb, &lb);
        const int same = x && y && la == lb && memcmp(x, y, (size_t)la) == 0;
        free(x);
        free(y);
        if (!same) return 0;
    }
    return n > 0;
}

static int copy_files(const char *a, const char *b) {
    char names[32][64];
    const int n = list_dir(a, 0, names, 32);
    host_mkdir(b);
    for (int i = 0; i < n; i++) {
        char pa[1200], pb[1200];
        snprintf(pa, sizeof pa, "%s/%s", a, names[i]);
        snprintf(pb, sizeof pb, "%s/%s", b, names[i]);
        if (copy_one(pa, pb) != 0) return -1;
    }
    return n > 0 ? 0 : -1;
}

static void when(time_t t, char out[32]) {
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    strftime(out, 32, "%Y-%m-%d %H:%M:%S", &tmv);
}

/* NPJH50332 followed by capital letters and digits only: a PSP save folder of this game. */
static int is_save_folder(const char *name) {
    if (strncmp(name, GAME_ID, strlen(GAME_ID))) return 0;
    for (const char *c = name + strlen(GAME_ID); *c; c++)
        if (!((*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9'))) return 0;
    return 1;
}

int saves_import(const char *game_dir, const char *savedata) {
    char names[16][64];
    const int n = list_dir(game_dir, 1, names, 16);
    int copied = 0;
    for (int i = 0; i < n; i++) {
        if (!is_save_folder(names[i])) continue;
        char src[1100], dst[1100], sfo[1200];
        snprintf(src, sizeof src, "%s/%s", game_dir, names[i]);
        snprintf(sfo, sizeof sfo, "%s/PARAM.SFO", src);
        if (!file_exists(sfo)) continue;
        snprintf(dst, sizeof dst, "%s/%s", savedata, names[i]);
        snprintf(sfo, sizeof sfo, "%s/PARAM.SFO", dst);
        const time_t ts = newest(src), td = file_exists(sfo) ? newest(dst) : 0;
        char ws[32], wd[32];
        when(ts, ws);
        when(td, wd);
        if (!td) {
            if (copy_files(src, dst) != 0) {
                say("saves: could not copy %s (%s) to %s", src, ws, dst);
                tell_user("Save %s next to the game could not be copied in: see the log.", names[i]);
                continue;
            }
            say("saves: copied %s (%s) to %s; the folder next to the game is kept as it is", src, ws, dst);
            tell_user("Save %s copied in from next to the game.", names[i]);
            copied++;
        } else if (same_files(src, dst)) {
            say("saves: %s is already the same as %s", src, dst);
        } else if (ts > td) {
            char bdir[1100];
            if (psp_savedata_backup_dir(dst, names[i], bdir, sizeof bdir) != 0) {
                say("saves: %s (%s) is newer than %s (%s), but the port's copy could not be backed up: not copied",
                    src, ws, dst, wd);
                tell_user("Save %s next to the game is newer, but was not copied in: see the log.", names[i]);
                continue;
            }
            if (copy_files(src, dst) != 0) {
                say("saves: could not copy %s to %s; the port's earlier copy is in %s", src, dst, bdir);
                tell_user("Save %s could not be copied in: see the log.", names[i]);
                continue;
            }
            say("saves: %s (%s) is newer than the port's copy (%s): copied in; the port's copy was kept in %s",
                src, ws, wd, bdir);
            const char *shown = strstr(bdir, "SAVEDATA_BACKUP");
            tell_user("Save %s copied in from next to the game (newer). Old copy: %s", names[i], shown ? shown : bdir);
            copied++;
        } else {
            say("saves: %s (%s) is not newer than the port's %s (%s): left as it is", src, ws, dst, wd);
        }
    }
    return copied;
}

#ifndef PSP2I_SAVES_TEST
static void runtime_notice(const char *text) {
    gamelog_note("saves: %s", text);
    notice_post(text, 12000);
}

void saves_init(const char *game_dir) {
    psp_savedata_set_notice(runtime_notice);
    char savedata[1100];
    psp_io_host_path("ms0:/PSP/SAVEDATA", savedata, sizeof savedata);
    saves_import(game_dir, savedata);
}
#endif
