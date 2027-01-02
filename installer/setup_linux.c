/* InfinityPlus1-Setup on Linux and the Steam Deck: installs the
 * game from the player's own disc, as the Windows setup (setup.c) does, in an SDL3 window drawn as
 * the game's settings menu is (ui.c). Keyboard, mouse and controller.
 *
 * The self-extracting InfinityPlus1-Setup-linux.sh unpacks this program, libSDL3.so.0 and
 * payload/ into a temporary folder and starts it. payload/ holds:
 *   manifest.txt        the EBOOT code region and hash this build was made from, and its date
 *   files/              copied into the install folder as they are (README.md, LICENSE, PROVENANCE.md, docs/,
 *                       licenses/README.txt, keys/README.txt, server/, icon.png); the licence
 *                       texts come from the kit (build_game.sh)
 *   kit/                the Linux build kit (step 4) -> <install>/build/kit
 *   zig-x86_64-linux-<version>.tar.xz   -> unpacked into <install>/build/zig
 * Nothing is downloaded. Everything goes into the install folder, except the menu entry
 * (~/.local/share/applications), the desktop shortcut (when ticked) and, when ticked, the Steam
 * shortcut (steam_shortcuts.c, only while Steam is closed).
 *
 * Without the window (tests, scripts):
 *   InfinityPlus1-Setup --install --game <psp2i.iso> [--patch <english.xdelta>] [--us <us.iso>] --dir <folder>
 *                       [--noshortcut] [--nobuildtools] [--steam] [--android]
 * prints what it does and exits 0 (done), 1 (failed) or 2 (bad arguments or discs).
 * An update, as the game starts it (port/host/main.c setup_start; the .sh hands it on):
 *   InfinityPlus1-Setup --update --dir <folder>     the same window: it starts by itself, and at the end the game
 * To start the game when the window closes, its path goes into the file PLUS1_RELAUNCH names: the .sh does it, once the
 * temporary folder is gone.
 *   InfinityPlus1-Setup --code-hash <EBOOT.BIN>   the code hash for manifest.txt (the build script)
 *
 * MIT License (see LICENSE at the repository root). */
#define _GNU_SOURCE
#include <SDL3/SDL.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include "discs.h"
#include "icons.h"
#include "pad_bind.h"
#include "plus1_version.h"   /* from VERSION (port/cmake/Version.cmake) */
#include "steam_shortcuts.h"
#include "ui.h"
#include "vcdiff.h"
#include "voices.h"
#include "winkeys.h"

extern char **environ;

#define ENGLISH_ISO "Phantasy Star Portable 2 Infinity (English).iso"
#define PHONE_FILE  "InfinityPlus1-Android.plus1"   /* the game's code for the Android app */
#define REAL_JPN0   1581700       /* PPSSPP's real jpn0.pgf, as the Windows setup checks */
#define PATHN       1024

enum { K_NEUTRAL, K_OK, K_ERROR };
enum { B_GAME, B_PATCH, B_US, B_DIR, B_N };

/* ---- the payload and its manifest ---- */
static char g_self_dir[PATHN];     /* where this program and payload/ are */
static char g_setup_dir[PATHN];    /* where the .sh was (discs next to it fill the boxes) */
static char g_built[80] = "?";
static uint32_t g_code_lo, g_code_hi;
static uint64_t g_code_hash;
static char g_zig_name[200];       /* zig-x86_64-linux-<version>.tar.xz */

/* ---- the job and its log ---- */
typedef struct {
    char game[PATHN], patch[PATHN], us[PATHN], dir[PATHN];
    int needs_patch, shortcut, keep_tools, steam, phone, update;   /* update: the menu entry and shortcuts stay as they are */
} job;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOG_LINES 400
static char g_log[LOG_LINES][160];
static int g_log_err[LOG_LINES];
static int g_nlog;
static int g_cli;                       /* no window: the log goes to stdout */
static FILE *g_logfile;
static FILE *g_wlog;                    /* the window's own log: ~/.local/state/InfinityPlus1/setup_window_log.txt */
static char g_wlog_path[1100];
static _Atomic int g_cancel, g_running, g_result = -1;
static _Atomic int g_progress_milli;    /* 0..1000 */
static _Atomic pid_t g_child;

static void slog(int err, const char *fmt, ...) {
    char l[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l, sizeof l, fmt, ap);
    va_end(ap);
    if (g_cli) { printf("%s%s\n", err ? "! " : "", l); fflush(stdout); }
    if (g_logfile) { fprintf(g_logfile, "%s%s\n", err ? "! " : "", l); fflush(g_logfile); }
    if (g_wlog) { fprintf(g_wlog, "%s%s\n", err ? "! " : "", l); fflush(g_wlog); }
    pthread_mutex_lock(&g_lock);
    for (size_t at = 0; at < strlen(l) || at == 0; at += 100) {   /* long lines wrap at 100 characters */
        if (g_nlog == LOG_LINES) { memmove(g_log, g_log[1], sizeof g_log - sizeof g_log[0]); memmove(g_log_err, g_log_err + 1, sizeof g_log_err - sizeof g_log_err[0]); g_nlog--; }
        snprintf(g_log[g_nlog], sizeof g_log[0], "%s%.100s", at ? "  " : "", l + at);
        g_log_err[g_nlog++] = err;
        if (strlen(l) <= 100) break;
    }
    pthread_mutex_unlock(&g_lock);
}
static void progress(double f) { g_progress_milli = (int)(f * 1000.0); }

/* ---- files ---- */
static int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }
static int dir_exists(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static int64_t file_size(const char *p) { struct stat st; return stat(p, &st) == 0 ? (int64_t)st.st_size : -1; }
static const char *name_of(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static void parent_of(const char *p, char *out, size_t cap) {
    snprintf(out, cap, "%s", p);
    char *s = strrchr(out, '/');
    if (s && s != out) *s = 0;
    else if (s) s[1] = 0;
}
static int mkdirs(const char *p) {
    char b[PATHN];
    snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++)
        if (*s == '/') { *s = 0; if (mkdir(b, 0755) != 0 && errno != EEXIST) return -1; *s = '/'; }
    return mkdir(b, 0755) == 0 || errno == EEXIST ? 0 : -1;
}
static int same_file(const char *a, const char *b) {
    struct stat x, y;
    return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}
static int copy_file(const char *from, const char *to, int report) {
    char tmp[PATHN + 16];
    snprintf(tmp, sizeof tmp, "%s.part", to);
    const int in = open(from, O_RDONLY | O_CLOEXEC);
    if (in < 0) return -1;
    struct stat st;
    fstat(in, &st);
    const int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st.st_mode & 0777);
    if (out < 0) { close(in); return -1; }
    static char buf[1 << 20];
    int64_t done = 0;
    int ok = 1;
    for (;;) {
        if (g_cancel) { ok = 0; break; }
        const ssize_t r = read(in, buf, sizeof buf);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { ok = 0; break; }
        if (r == 0) break;
        for (ssize_t w = 0; w < r;) {
            const ssize_t k = write(out, buf + w, (size_t)(r - w));
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) { ok = 0; break; }
            w += k;
        }
        if (!ok) break;
        done += r;
        if (report && st.st_size) progress(0.05 + 0.15 * (double)done / (double)st.st_size);
    }
    close(in);
    if (close(out) != 0) ok = 0;
    if (!ok || rename(tmp, to) != 0) { remove(tmp); return -1; }
    return 0;
}
/* from/* into to/, recursively; files kept (not replaced) when keep_existing and there already */
static int copy_tree(const char *from, const char *to, int *count) {
    DIR *d = opendir(from);
    if (!d) return -1;
    if (mkdirs(to) != 0) { closedir(d); return -1; }
    int r = 0;
    for (struct dirent *e; r == 0 && (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char a[PATHN], b[PATHN];
        snprintf(a, sizeof a, "%s/%s", from, e->d_name);
        snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        if (dir_exists(a)) r = copy_tree(a, b, count);
        else if (copy_file(a, b, 0) != 0) { slog(1, "Cannot write %s.", b); r = -1; }
        else (*count)++;
    }
    closedir(d);
    return r;
}
static int remove_tree(const char *p) {
    struct stat st;
    if (lstat(p, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return unlink(p);
    DIR *d = opendir(p);
    if (!d) return -1;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char c[PATHN];
        snprintf(c, sizeof c, "%s/%s", p, e->d_name);
        remove_tree(c);
    }
    closedir(d);
    return rmdir(p);
}
static uint64_t tree_bytes(const char *p) {
    struct stat st;
    if (lstat(p, &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return (uint64_t)st.st_size;
    uint64_t n = 0;
    DIR *d = opendir(p);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char c[PATHN];
        snprintf(c, sizeof c, "%s/%s", p, e->d_name);
        n += tree_bytes(c);
    }
    closedir(d);
    return n;
}

/* ---- a program, its output lines into the log ---- */
static int run(char *const argv[], const char *quiet_prefix) {
    int fd[2];
    if (pipe2(fd, O_CLOEXEC) != 0) return -1;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 2);
    pid_t pid;
    const int rc = posix_spawn(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fd[1]);
    if (rc != 0) { close(fd[0]); slog(1, "Cannot start %s.", argv[0]); return -1; }
    g_child = pid;
    FILE *f = fdopen(fd[0], "r");
    char line[600];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] && !(quiet_prefix && !strncmp(line, quiet_prefix, strlen(quiet_prefix)))) slog(0, "  %s", line);
    }
    if (f) fclose(f);
    int st = 0;
    waitpid(pid, &st, 0);
    g_child = 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

/* ---- checking the inputs (as setup.c) ---- */
static int is_untranslated(const char *iso) {
    FILE *f = fopen(iso, "rb");
    if (!f) return 0;
    int64_t off;
    uint32_t size;
    char magic[4] = { 0 };
    int r = 0;
    if (disc_find(f, "PSP_GAME/SYSDIR/EBOOT.BIN", &off, &size) == 0 && fseeko(f, off, SEEK_SET) == 0 && fread(magic, 1, 4, f) == 4)
        r = !memcmp(magic, "~PSP", 4);
    fclose(f);
    return r;
}
static int check_game(const char *p, int *needs_patch, char *msg, size_t cap) {
    *needs_patch = 0;
    if (!p[0]) { snprintf(msg, cap, "Required: your Phantasy Star Portable 2 Infinity disc image, English-patched or untranslated."); return K_NEUTRAL; }
    if (!file_exists(p)) { snprintf(msg, cap, "There is no such file."); return K_ERROR; }
    char id[16], why[300];
    if (disc_id(p, id, sizeof id) != 0) { snprintf(msg, cap, "This is not a PSP disc image."); return K_ERROR; }
    if (!strcmp(id, DISC_ID_PSP2US)) { snprintf(msg, cap, "This is the US Phantasy Star Portable 2: it goes in box 3."); return K_ERROR; }
    if (strcmp(id, DISC_ID_PSP2I)) { snprintf(msg, cap, "This is %s, not Phantasy Star Portable 2 Infinity (%s).", id, DISC_ID_PSP2I); return K_ERROR; }
    if (is_untranslated(p)) {
        snprintf(msg, cap, "OK: Phantasy Star Portable 2 Infinity, untranslated (%.1f GB). Box 2's patch makes an English copy of it.", file_size(p) / 1073741824.0);
        *needs_patch = 1;
        return K_OK;
    }
    if (disc_check_eboot(p, g_code_lo, g_code_hi, g_code_hash, why, sizeof why) != 0) { snprintf(msg, cap, "This disc image %s.", why); return K_ERROR; }
    snprintf(msg, cap, "OK: Phantasy Star Portable 2 Infinity, English-patched (%.1f GB).", file_size(p) / 1073741824.0);
    return K_OK;
}
static void to_wide(const char *s, wchar_t *out, size_t cap) {   /* UTF-8 -> wchar_t (vcdiff's paths) */
    size_t o = 0;
    const unsigned char *u = (const unsigned char *)s;
    while (*u && o + 1 < cap) {
        uint32_t c = *u++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3F >> more;
        while (more-- && (*u & 0xC0) == 0x80) c = c << 6 | (*u++ & 0x3F);
        out[o++] = (wchar_t)c;
    }
    out[o] = 0;
}
static int check_patch(const char *p, const char *game, int game_ok, int needs, int *ok, char *msg, size_t cap) {
    *ok = 0;
    if (!game_ok || !needs) {
        *ok = 1;
        if (!game_ok) snprintf(msg, cap, "Only for an untranslated disc in box 1: the fan translation's English patch (.xdelta).");
        else snprintf(msg, cap, "Not needed: the disc in box 1 is English-patched already%s.", p[0] ? " (this file is left alone)" : "");
        return K_NEUTRAL;
    }
    if (!p[0]) { snprintf(msg, cap, "Required for the untranslated disc: the English patch (PSPo2 Infinity English v2.xdelta)."); return K_NEUTRAL; }
    if (!file_exists(p)) { snprintf(msg, cap, "There is no such file."); return K_ERROR; }
    wchar_t wp[PATHN], wg[PATHN];
    to_wide(p, wp, PATHN);
    to_wide(game, wg, PATHN);
    char app[600], err[300];
    if (vcdiff_info(wp, app, sizeof app, err, sizeof err) != 0) { snprintf(msg, cap, "This file %s.", err); return K_ERROR; }
    if (vcdiff_apply(wg, wp, NULL, 1, NULL, NULL, err, sizeof err) != 0) { snprintf(msg, cap, "This patch can't be used: %s.", err); return K_ERROR; }
    snprintf(msg, cap, "OK: the English patch, and it fits this disc.");
    *ok = 1;
    return K_OK;
}
static int check_us(const char *p, char *msg, size_t cap) {
    if (!p[0]) { snprintf(msg, cap, "Optional. Without it the story movies (with the fan subtitles) and voice clips stay in Japanese."); return K_NEUTRAL; }
    if (!file_exists(p)) { snprintf(msg, cap, "There is no such file."); return K_ERROR; }
    char id[16];
    if (disc_id(p, id, sizeof id) != 0) { snprintf(msg, cap, "This is not a PSP disc image."); return K_ERROR; }
    if (!strcmp(id, DISC_ID_PSP2I)) { snprintf(msg, cap, "This is Phantasy Star Portable 2 Infinity: it goes in box 1."); return K_ERROR; }
    if (!strcmp(id, "NPJH-50043")) { snprintf(msg, cap, "This is the Japanese PSP2: the English voices come from the US release (%s).", DISC_ID_PSP2US); return K_ERROR; }
    if (strcmp(id, DISC_ID_PSP2US)) { snprintf(msg, cap, "This is %s, not the US Phantasy Star Portable 2 (%s).", id, DISC_ID_PSP2US); return K_ERROR; }
    snprintf(msg, cap, "OK: Phantasy Star Portable 2 (US). The %d story movies and %d voice clips will play in English.", voices_movie_count(), voices_clip_count());
    return K_OK;
}
/* An English-patched PSP2i disc in dir (an earlier install), into out. */
static int find_patched_iso(const char *dir, char *out, size_t cap) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int found = 0;
    for (struct dirent *e; !found && (e = readdir(d)) != NULL;) {
        const size_t l = strlen(e->d_name);
        if (l < 5 || strcasecmp(e->d_name + l - 4, ".iso")) continue;
        char p[PATHN], why[300];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (disc_is_psp2i(p) && disc_check_eboot(p, g_code_lo, g_code_hi, g_code_hash, why, sizeof why) == 0) { snprintf(out, cap, "%s", p); found = 1; }
    }
    closedir(d);
    return found;
}
static int is_install(const char *dir) {
    char p[PATHN];
    snprintf(p, sizeof p, "%s/InfinityPlus1", dir);
    return file_exists(p);
}
static int check_dir(const char *p, const char *game, int needs_patch, int with_us, char *msg, size_t cap) {
    if (!p[0]) { snprintf(msg, cap, "Required: the folder to install into."); return K_NEUTRAL; }
    if (p[0] != '/') { snprintf(msg, cap, "Give the whole path (it starts with /)."); return K_ERROR; }
    const int update = is_install(p);
    uint64_t need = 450ull * 1048576 + 1100ull * 1048576;   /* the kit, Zig and the build; the game */
    if (game[0] && file_exists(game)) {
        char there[PATHN];
        snprintf(there, sizeof there, "%s/%s", p, name_of(game));
        if (needs_patch) { char have[PATHN]; if (!find_patched_iso(p, have, sizeof have)) need += (uint64_t)file_size(game) + 16ull * 1048576; }
        else if (!same_file(game, there) && file_size(there) != file_size(game)) need += (uint64_t)file_size(game);
    }
    if (with_us) need += 300ull * 1048576;
    char probe[PATHN];
    snprintf(probe, sizeof probe, "%s", p);
    while (!dir_exists(probe) && strlen(probe) > 1) { char up[PATHN]; parent_of(probe, up, sizeof up); if (!strcmp(up, probe)) break; snprintf(probe, sizeof probe, "%s", up); }
    struct statvfs vs;
    const int have_free = statvfs(probe, &vs) == 0;
    const double freeb = have_free ? (double)vs.f_bavail * (double)vs.f_frsize : 0;
    if (have_free && freeb < (double)need) {
        snprintf(msg, cap, "Not enough space there: it needs %.1f GB and %.1f GB is free.", need / 1073741824.0, freeb / 1073741824.0);
        return K_ERROR;
    }
    if (dir_exists(p) && access(p, W_OK) != 0) { snprintf(msg, cap, "This folder can't be written to."); return K_ERROR; }
    snprintf(msg, cap, "%s Needs %.1f GB%s", update ? "OK: updates the InfinityPlus1 there (saves and settings stay)." :
             dir_exists(p) ? "OK: the folder is there." : "OK: the folder will be made.", need / 1073741824.0,
             have_free ? "" : " (free space unknown).");
    if (have_free) { size_t n = strlen(msg); snprintf(msg + n, cap - n, ", %.1f GB free.", freeb / 1073741824.0); }
    return K_OK;
}

/* ---- the install steps ---- */
static int patch_progress(void *user, uint64_t done, uint64_t total) {
    (void)user;
    if (total) progress(0.05 + 0.15 * (double)done / (double)total);
    return g_cancel ? -1 : 0;
}
static int put_disc(const job *j) {
    char dst[PATHN], have[PATHN];
    if (j->needs_patch) {
        if (find_patched_iso(j->dir, have, sizeof have)) { slog(0, "An English-patched disc is in the folder already: %s", name_of(have)); return 0; }
        snprintf(dst, sizeof dst, "%s/%s", j->dir, ENGLISH_ISO);
        slog(0, "Making the English disc from %s with the patch...", name_of(j->game));
        wchar_t wg[PATHN], wp[PATHN], wd[PATHN];
        char tmp[PATHN + 8], err[300];
        snprintf(tmp, sizeof tmp, "%s.part", dst);
        to_wide(j->game, wg, PATHN);
        to_wide(j->patch, wp, PATHN);
        to_wide(tmp, wd, PATHN);
        if (vcdiff_apply(wg, wp, wd, 0, patch_progress, NULL, err, sizeof err) != 0 || rename(tmp, dst) != 0) {
            remove(tmp);
            slog(1, "The English disc could not be made: %s.", err);
            return -1;
        }
        char why[300];
        if (disc_check_eboot(dst, g_code_lo, g_code_hi, g_code_hash, why, sizeof why) != 0) { slog(1, "The patched disc %s.", why); return -1; }
        slog(0, "English disc made and checked: %s (%.1f GB).", ENGLISH_ISO, file_size(dst) / 1073741824.0);
        return 0;
    }
    snprintf(dst, sizeof dst, "%s/%s", j->dir, name_of(j->game));
    if (same_file(j->game, dst)) { slog(0, "The game disc is in the install folder already."); return 0; }
    if (file_size(dst) == file_size(j->game)) { slog(0, "The game disc is there already: %s", name_of(j->game)); return 0; }
    slog(0, "Copying the game disc (%.1f GB)...", file_size(j->game) / 1073741824.0);
    if (copy_file(j->game, dst, 1) != 0) { if (!g_cancel) slog(1, "Could not copy the disc (%s).", strerror(errno)); return -1; }
    return 0;
}
static int installed_iso(const job *j, char *out, size_t cap) {
    if (find_patched_iso(j->dir, out, cap)) return 0;
    return -1;
}
static uint64_t fnv64(const uint8_t *p, size_t n) { uint64_t h = 0xCBF29CE484222325ull; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001B3ull; } return h; }

static void count_build(const char *work, int *srcs, int *objs) {   /* the compile's progress: .o made of .c */
    *srcs = *objs = 0;
    char p[PATHN];
    for (int k = 0; k < 2; k++) {
        snprintf(p, sizeof p, "%s/%s", work, k ? "obj" : "gen");
        DIR *d = opendir(p);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d)) != NULL;) {
            const size_t l = strlen(e->d_name);
            if (!k && l > 2 && !strcmp(e->d_name + l - 2, ".c")) (*srcs)++;
            if (k && l > 2 && !strcmp(e->d_name + l - 2, ".o")) (*objs)++;
        }
        closedir(d);
    }
}
static void *build_watch(void *arg) {
    const char *work = (const char *)arg;
    while (g_running && g_child >= 0) {
        int s, o;
        count_build(work, &s, &o);
        if (s) progress(0.25 + 0.55 * (double)o / (double)s);
        usleep(500000);
        if (g_child == 0) break;
    }
    return NULL;
}
/* phone: the game's code for the Android app instead. */
static int build_game(const job *j, const char *iso, int phone) {
    char kit[PATHN], zig[PATHN], work[PATHN], eboot[PATHN], stamp_path[PATHN], exe[PATHN], script[PATHN];
    snprintf(kit, sizeof kit, "%s/build/kit", j->dir);
    snprintf(work, sizeof work, "%s/build/work", j->dir);
    snprintf(eboot, sizeof eboot, "%s/EBOOT.BIN", work);
    snprintf(stamp_path, sizeof stamp_path, "%s/%s", work, phone ? "built_phone.txt" : "built.txt");
    snprintf(exe, sizeof exe, "%s/%s", j->dir, phone ? PHONE_FILE : "InfinityPlus1");
    snprintf(script, sizeof script, "%s/build_game.sh", kit);
    snprintf(zig, sizeof zig, "%s/build/zig/%.*s/zig", j->dir, (int)(strlen(g_zig_name) - strlen(".tar.xz")), g_zig_name);
    if (!file_exists(script) || !file_exists(zig)) { slog(1, "The build kit is missing from %s/build: the setup is damaged.", j->dir); return -1; }
    if (mkdirs(work) != 0) { slog(1, "Cannot make %s.", work); return -1; }
    /* the EBOOT from the English disc */
    FILE *f = fopen(iso, "rb");
    int64_t off;
    uint32_t size;
    uint8_t *b = NULL;
    if (!f || disc_find(f, "PSP_GAME/SYSDIR/EBOOT.BIN", &off, &size) != 0 || !(b = (uint8_t *)malloc(size)) ||
        fseeko(f, off, SEEK_SET) != 0 || fread(b, 1, size, f) != size) {
        if (f) fclose(f);
        free(b);
        slog(1, "Cannot read the EBOOT from %s.", name_of(iso));
        return -1;
    }
    fclose(f);
    char stamp[200], have[200] = "";
    char abi[40] = "";
    if (phone) {                               /* an app's update needs a new one only when the two would not fit */
        char ap[PATHN];
        snprintf(ap, sizeof ap, "%s/android/abi.txt", kit);
        FILE *a = fopen(ap, "rb");
        if (a) { const size_t n = fread(abi, 1, sizeof abi - 1, a); abi[n] = 0; fclose(a); }
    }
    snprintf(stamp, sizeof stamp, "eboot %016llX, %s %s\n", (unsigned long long)fnv64(b, size), phone ? "phone" : "setup", phone ? abi : g_built);
    FILE *s = fopen(stamp_path, "rb");
    if (s) { size_t n = fread(have, 1, sizeof have - 1, s); have[n] = 0; fclose(s); }
    if (file_exists(exe) && !strcmp(have, stamp)) { free(b); slog(0, "The game code is unchanged (the same EBOOT and setup): %s kept.", name_of(exe)); return 0; }
    remove(stamp_path);
    FILE *e = fopen(eboot, "wb");
    const int ok = e && fwrite(b, 1, size, e) == size;
    if (e) fclose(e);
    free(b);
    if (!ok) { slog(1, "Cannot write %s.", eboot); return -1; }
    slog(0, phone ? "Building the phone's game file (a few minutes more)..." : "Building the game on this PC from your disc's code (a few minutes)...");
    const time_t t0 = time(NULL);
    char *argv[] = { (char *)"/bin/bash", script, (char *)"--eboot", eboot, (char *)"--zig", zig, (char *)"--out", (char *)j->dir,
                     (char *)"--work", work, phone ? (char *)"--android" : NULL, exe, NULL };
    pthread_t w;
    g_child = -1;   /* the watcher waits for the child */
    pthread_create(&w, NULL, build_watch, work);
    const int r = run(argv, "allegrexrecomp:");
    g_child = 0;
    pthread_join(w, NULL);
    remove(eboot);   /* the game code is not kept in the clear; gen/ stays for the next build */
    if (r != 0 || !file_exists(exe)) { slog(1, "The build failed: the lines before this one say why."); return -1; }
    s = fopen(stamp_path, "wb");
    if (s) { fputs(stamp, s); fclose(s); }
    slog(0, "Built %s in %ld s.", name_of(exe), (long)(time(NULL) - t0));
    return 0;
}
static int unpack_tools(const job *j) {   /* the kit and Zig into <dir>/build */
    char from[PATHN], to[PATHN], zdir[PATHN], ztar[PATHN];
    snprintf(from, sizeof from, "%s/payload/kit", g_self_dir);
    snprintf(to, sizeof to, "%s/build/kit", j->dir);
    remove_tree(to);
    int n = 0;
    if (copy_tree(from, to, &n) != 0) { slog(1, "Cannot unpack the build kit into %s.", to); return -1; }
    snprintf(zdir, sizeof zdir, "%s/build/zig", j->dir);
    char zexe[PATHN];
    snprintf(zexe, sizeof zexe, "%s/%.*s/zig", zdir, (int)(strlen(g_zig_name) - strlen(".tar.xz")), g_zig_name);
    if (file_exists(zexe)) { slog(0, "Build tools: Zig is there already (kept from the last install)."); return 0; }
    remove_tree(zdir);
    if (mkdirs(zdir) != 0) { slog(1, "Cannot make %s.", zdir); return -1; }
    snprintf(ztar, sizeof ztar, "%s/payload/%s", g_self_dir, g_zig_name);
    slog(0, "Unpacking the build tools (Zig)...");
    char *argv[] = { (char *)"/bin/tar", (char *)"-xJf", ztar, (char *)"-C", zdir, NULL };
    if (run(argv, NULL) != 0 || !file_exists(zexe)) { slog(1, "Cannot unpack Zig into %s.", zdir); return -1; }
    return 0;
}
static void drop_build_tools(const job *j) {
    char a[PATHN], b[PATHN];
    snprintf(a, sizeof a, "%s/build/zig", j->dir);
    snprintf(b, sizeof b, "%s/build/work/zigcache", j->dir);
    const uint64_t bytes = tree_bytes(a) + tree_bytes(b);
    remove_tree(a);
    remove_tree(b);
    slog(0, "Build tools: Zig and its cache deleted, as chosen (%.0f MB freed; an update that rebuilds unpacks them again).", bytes / 1048576.0);
}
static void voices_line(void *user, int error, const char *line) { (void)user; slog(error, "%s", line); }

static void copy_fonts(const job *j) {   /* the real PSP fonts from PPSSPP, as the Windows setup */
    const char *home = getenv("HOME");
    if (!home) return;
    static const char *const FROM[] = { ".config/ppsspp/PSP/NAND/flash0/font", ".var/app/org.ppsspp.PPSSPP/config/ppsspp/PSP/NAND/flash0/font" };
    for (size_t i = 0; i < sizeof FROM / sizeof FROM[0]; i++) {
        char d[PATHN], jp[PATHN];
        snprintf(d, sizeof d, "%s/%s", home, FROM[i]);
        snprintf(jp, sizeof jp, "%s/jpn0.pgf", d);
        if (file_size(jp) != REAL_JPN0) continue;
        char to[PATHN];
        snprintf(to, sizeof to, "%s/GameData/flash/font", j->dir);
        int n = 0;
        if (copy_tree(d, to, &n) == 0) slog(0, "PSP fonts: %d copied from PPSSPP (the real fonts, %s).", n, d);
        return;
    }
    char have[PATHN];
    snprintf(have, sizeof have, "%s/GameData/flash/font/jpn0.pgf", j->dir);
    if (!file_exists(have)) slog(0, "PSP fonts: no PPSSPP with the real fonts found; the game uses its own text (docs: the README's \"PSP system fonts\").");
}

static int write_desktop(const char *path, const job *j) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "[Desktop Entry]\nType=Application\nName=InfinityPlus1\nGenericName=Phantasy Star Portable 2 Infinity\n"
               "Comment=Phantasy Star Portable 2 Infinity, recompiled\nExec=\"%s/InfinityPlus1\"\nPath=%s\nIcon=%s/icon.png\n"
               "Terminal=false\nCategories=Game;\n", j->dir, j->dir, j->dir);
    const int ok = fclose(f) == 0;
    chmod(path, 0755);
    return ok ? 0 : -1;
}
static void shortcuts(const job *j) {
    const char *home = getenv("HOME");
    if (!home) return;
    char p[PATHN];
    snprintf(p, sizeof p, "%s/.local/share/applications", home);
    mkdirs(p);
    snprintf(p, sizeof p, "%s/.local/share/applications/infinityplus1.desktop", home);
    if (write_desktop(p, j) == 0) slog(0, "Made the InfinityPlus1 menu entry (Games).");
    else slog(1, "Could not make the menu entry %s.", p);
    if (j->shortcut) {
        char desk[PATHN];
        const char *x = getenv("XDG_DESKTOP_DIR");
        if (x && x[0]) snprintf(desk, sizeof desk, "%s", x);
        else snprintf(desk, sizeof desk, "%s/Desktop", home);
        mkdirs(desk);
        snprintf(p, sizeof p, "%s/InfinityPlus1.desktop", desk);
        if (write_desktop(p, j) == 0) slog(0, "Made the InfinityPlus1 shortcut on the desktop.");
        else slog(1, "Could not make the desktop shortcut: start InfinityPlus1 in %s instead.", j->dir);
    }
    if (j->steam) {
        if (steam_running()) { slog(1, "Steam is running: close it, then run the setup again with \"Add to Steam\" (or add the game in Steam: Games > Add a Non-Steam Game)."); return; }
        char dirs[16][1024];
        const int n = steam_config_dirs(home, dirs, 16);
        if (!n) { slog(1, "No Steam account found under %s: add the game in Steam (Games > Add a Non-Steam Game).", home); return; }
        char exe[PATHN], icon[PATHN];
        snprintf(exe, sizeof exe, "%s/InfinityPlus1", j->dir);
        snprintf(icon, sizeof icon, "%s/icon.png", j->dir);
        for (int i = 0; i < n; i++) {
            char vdf[1100], why[300];
            snprintf(vdf, sizeof vdf, "%s/shortcuts.vdf", dirs[i]);
            const int r = steam_shortcuts_add_file(vdf, "InfinityPlus1", exe, j->dir, icon, why, sizeof why);
            if (r == 1) slog(0, "Added to Steam (%s; the old file kept as a .plus1-backup).", vdf);
            else if (r == 0) slog(0, "In Steam already (%s).", vdf);
            else slog(1, "Not added to Steam (%s): %s.", vdf, why);
        }
    }
}

static int install(job *j) {
    char p[PATHN];
    g_cancel = 0;
    progress(0.0);
    if (mkdirs(j->dir) != 0) { slog(1, "Cannot make %s.", j->dir); return 1; }
    snprintf(p, sizeof p, "%s/setup_log.txt", j->dir);
    g_logfile = fopen(p, "a");
    if (g_logfile) {
        const time_t t = time(NULL);
        char when[40];
        strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime(&t));
        fprintf(g_logfile, "---- InfinityPlus1-Setup %s (" PLUS1_VERSION ", game build %s)\n", when, g_built);
    }
    slog(0, "Installing into %s", j->dir);
    snprintf(p, sizeof p, "%s/GameData", j->dir);
    mkdirs(p);
    int r = 0, n = 0;
    snprintf(p, sizeof p, "%s/payload/files", g_self_dir);
    if (copy_tree(p, j->dir, &n) != 0) r = 1;
    else slog(0, "Copied %d files (README.md, the guides, the server, keys/README.txt).", n);
    progress(0.04);
    if (!r && put_disc(j) != 0) r = 1;
    progress(0.20);
    if (!r && !g_cancel && unpack_tools(j) != 0) r = 1;
    progress(0.25);
    if (!r && !g_cancel) {
        char iso[PATHN];
        if (installed_iso(j, iso, sizeof iso) != 0) { slog(1, "The English disc is not in %s.", j->dir); r = 1; }
        else if (build_game(j, iso, 0) != 0) r = 1;
        else if (j->phone && !g_cancel && build_game(j, iso, 1) != 0) r = 1;
        else if (!j->keep_tools) drop_build_tools(j);
        else slog(0, "Build tools: Zig and its cache kept in %s/build, as chosen (faster rebuilds on updates).", j->dir);
    }
    progress(0.85);
    int warn = 0;
    if (!r && !g_cancel && j->us[0] && voices_make(j->us, j->dir, voices_line, NULL) != 0) {
        warn = 1;
        slog(1, "The English voices could not be made: the game keeps its Japanese voices.");
    }
    progress(0.95);
    if (!r && !g_cancel && j->phone) slog(0, "For your phone: copy " PHONE_FILE " and %s from this folder to it, and choose them in the app.", installed_iso(j, p, sizeof p) == 0 ? name_of(p) : "the disc");
    if (!r && !g_cancel) { copy_fonts(j); if (!j->update) shortcuts(j); }
    if (g_cancel) { slog(1, "Stopped."); r = 1; }
    else if (r) slog(1, "The installation failed: the messages before this one say why.");
    else { progress(1.0); slog(0, "Done%s. Play with InfinityPlus1 in %s, or from the menu (Games).", warn ? ", with the problem above" : "", j->dir); }
    if (g_logfile) { fclose(g_logfile); g_logfile = NULL; }
    return r;
}

/* ---- startup: the payload, the auto-fill ---- */
static int load_manifest(void) {
    char p[PATHN], line[300];
    snprintf(p, sizeof p, "%s/payload/manifest.txt", g_self_dir);
    FILE *f = fopen(p, "r");
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "code_lo=", 8)) g_code_lo = (uint32_t)strtoul(line + 8, NULL, 0);
        else if (!strncmp(line, "code_hi=", 8)) g_code_hi = (uint32_t)strtoul(line + 8, NULL, 0);
        else if (!strncmp(line, "code_hash=", 10)) g_code_hash = strtoull(line + 10, NULL, 16);
        else if (!strncmp(line, "built=", 6)) snprintf(g_built, sizeof g_built, "%s", line + 6);
        else if (!strncmp(line, "zig=", 4)) snprintf(g_zig_name, sizeof g_zig_name, "%s", line + 4);
    }
    fclose(f);
    return g_code_hash && g_zig_name[0] ? 0 : -1;
}
/* Discs and the patch in dir fill the empty boxes (the folder the .sh is in). */
static void fill_from(const char *dir, char box[B_N][PATHN]) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        const size_t l = strlen(e->d_name);
        char p[PATHN], id[16];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (l > 4 && !strcasecmp(e->d_name + l - 4, ".iso") && disc_id(p, id, sizeof id) == 0) {
            /* PSP2i: an English-patched one wins over an untranslated one (no patching needed) */
            if (!strcmp(id, DISC_ID_PSP2I) && (!box[B_GAME][0] || (is_untranslated(box[B_GAME]) && !is_untranslated(p))))
                snprintf(box[B_GAME], PATHN, "%s", p);
            else if (!strcmp(id, DISC_ID_PSP2US) && !box[B_US][0]) snprintf(box[B_US], PATHN, "%s", p);
        } else if (l > 7 && !strcasecmp(e->d_name + l - 7, ".xdelta") && !box[B_PATCH][0]) snprintf(box[B_PATCH], PATHN, "%s", p);
    }
    closedir(d);
}

/* ---- the window ---- */
#define CW 480             /* its picture's units, as ui.h's; drawn as large as the window is */
#define CH 312
enum { R_GAME, R_PATCH, R_US, R_DIR, R_DESKTOP, R_TOOLS, R_STEAM, R_PHONE, R_INSTALL, R_QUIT, R_N };
static char g_box[B_N][PATHN];
static char g_msg[B_N][400];
static int g_kind[B_N], g_needs_patch, g_patch_ok;
static int g_opt_desktop = 1, g_opt_tools = 1, g_opt_steam = 0, g_opt_phone = 0;
static int g_sel = R_GAME;
static int g_update;                         /* --update: starts and ends by itself; 0 again when it fails */
static int g_input = IC_KEYS;                /* the prompts: what was used last (icons.h) */
static SDL_Window *g_win;
static char g_pick_note[300];
static _Atomic int g_pick_box = -1;          /* the box a dialog is open for */
static char g_pick_result[PATHN];
static _Atomic int g_pick_done;              /* 1: result in g_pick_result, 2: failed (g_pick_note) */

static void recheck(void) {
    g_kind[B_GAME] = check_game(g_box[B_GAME], &g_needs_patch, g_msg[B_GAME], sizeof g_msg[0]);
    g_kind[B_PATCH] = check_patch(g_box[B_PATCH], g_box[B_GAME], g_kind[B_GAME] == K_OK, g_needs_patch, &g_patch_ok, g_msg[B_PATCH], sizeof g_msg[0]);
    g_kind[B_US] = check_us(g_box[B_US], g_msg[B_US], sizeof g_msg[0]);
    g_kind[B_DIR] = check_dir(g_box[B_DIR], g_box[B_GAME], g_needs_patch, g_kind[B_US] == K_OK, g_msg[B_DIR], sizeof g_msg[0]);
    /* an update with an empty game box: that install's English disc (as the Windows setup) */
    char have[PATHN];
    if (!g_box[B_GAME][0] && g_kind[B_DIR] == K_OK && is_install(g_box[B_DIR]) && find_patched_iso(g_box[B_DIR], have, sizeof have)) {
        snprintf(g_box[B_GAME], PATHN, "%s", have);
        recheck();
    }
}
static int ready(void) {
    return g_kind[B_GAME] == K_OK && g_patch_ok && g_kind[B_US] != K_ERROR && g_kind[B_DIR] == K_OK && !g_running;
}

static int done_here(void) { return g_result == 0 && !g_running; }     /* installed: the button starts the game */

static struct { float x, y, w, h; } g_at[R_N];                       /* where the rows are, for the mouse */
static void place(int r, float x, float y, float w, float h) { g_at[r].x = x; g_at[r].y = y; g_at[r].w = w; g_at[r].h = h; }

/* A long path: its end shows. */
static void text_end(const ui *u, float size, float x, float y, float max, const char *s, uint32_t c) {
    char b[PATHN + 4];
    if (ui_width(UI_REGULAR, size, s) <= max) { ui_text(u, UI_REGULAR, size, x, y, s, c); return; }
    do { s++; while ((*s & 0xC0) == 0x80) s++; snprintf(b, sizeof b, "...%s", s); } while (*s && ui_width(UI_REGULAR, size, b) > max);
    ui_text(u, UI_REGULAR, size, x, y, b, c);
}

static void draw_bar(const ui *u, float x, float y, float w, float h) {
    const float f = (float)g_progress_milli / 1000.0f;
    ui_round(u, x, y, w, h, h / 2, 0xFF04101Fu, 0xFF0A1D38u, UI_EDGE_LO, 0.5f);
    if (f > 0.0f) ui_round(u, x + 1, y + 1, (w - 2) * f < h - 2 ? h - 2 : (w - 2) * f, h - 2, h / 2 - 1, g_result == 1 ? 0xFFFF8A80u : 0xFF7FE0FFu, g_result == 1 ? 0xFFC04038u : 0xFF2F8FD0u, 0, 0);
}
static void draw_log(const ui *u, float y, float h) {
    const float line = 8.4f;
    ui_box(u, 12, y, CW - 24, h, 0, 0, 0, 6, 0xC004101Fu, 0xC004101Fu, UI_EDGE_LO, 0.5f);
    const int lines = (int)((h - 5.0f) / line);
    pthread_mutex_lock(&g_lock);
    for (int i = 0, k = g_nlog > lines ? g_nlog - lines : 0; k < g_nlog; k++, i++)
        ui_text_cut(u, UI_REGULAR, 6.9f, 18, y + 4.0f + (float)i * line, CW - 36, g_log[k], g_log_err[k] ? UI_RED : UI_DIM);
    pthread_mutex_unlock(&g_lock);
}
static float prompt(const ui *u, float x, int pad, int key, const char *what) {
    const float y = CH - 14.0f;
    x += ui_button(u, x, y, g_input, g_input == IC_KEYS ? key : pad) + 2.5f;
    return x + ui_text(u, UI_REGULAR, 7.6f, x, y + 0.8f, what, UI_TEXT) + 9.0f;
}
static void draw_button(const ui *u, int r, float x, float y, float w, const char *name, int can) {
    const int sel = g_sel == r;
    if (sel) ui_pick(u, x, y, w, 15.0f);
    else ui_box(u, x, y, w, 15.0f, 0, 3.5f, 0, 3.5f, 0xC0102846u, 0xC00A1B33u, UI_EDGE_LO, 0.5f);
    ui_text_mid(u, sel ? UI_BOLD : UI_REGULAR, 8.8f, x + w / 2, y + 4.4f, name, !can ? UI_DIM : sel ? UI_WHITE : UI_TEXT);
    place(r, x, y, w, 15.0f);
}

static void draw(menu_image *im) {
    const ui o = ui_on(im), *u = &o;
    ui_box(u, 0, 0, CW, CH, 0, 0, 0, 0, 0xFF123A5Cu, 0xFF050F22u, 0, 0);
    memset(g_at, 0, sizeof g_at);
    ui_panel(u, 6, 5, CW - 12, CH - 23);
    ui_title(u, 6.8f, 5.8f, CW - 13.6f, 16.0f);
    ui_text(u, UI_BOLD, 10.0f, 16, 10.0f, g_update ? "InfinityPlus1 Update" : "InfinityPlus1 Setup", UI_WHITE);
    ui_text_right(u, UI_REGULAR, 7.6f, CW - 20, 11.2f, PLUS1_VERSION, UI_TEXT);
    if (g_update) {
        ui_text_mid(u, UI_BOLD, 11.0f, CW / 2, 42, "Installing the new version", UI_WHITE);
        ui_text_mid(u, UI_REGULAR, 8.2f, CW / 2, 58, "This takes a few minutes. The game starts again by itself.", UI_TEXT);
        ui_text_mid(u, UI_REGULAR, 8.2f, CW / 2, 69, "Your saves and settings stay.", UI_DIM);
        draw_bar(u, 90, 88, CW - 180, 9);
        draw_log(u, 112, CH - 23 - 112 - 2);
        prompt(u, 14, PADI_CIRCLE, VK_ESCAPE, "Stop");
        return;
    }
    static const char *const LABEL[B_N] = { "1  Game disc", "2  English patch", "3  US PSP2 disc", "4  Install folder" };
    float y = 27;
    for (int b = 0; b < B_N; b++) {
        const int sel = g_sel == b;
        if (sel) ui_pick(u, 12, y - 2, CW - 24, 15.5f);
        ui_text(u, sel ? UI_BOLD : UI_REGULAR, 8.8f, 18, y + 2.4f, LABEL[b], UI_WHITE);
        ui_box(u, 104, y - 0.4f, CW - 104 - 18, 12.2f, 0, 2.5f, 0, 2.5f, sel ? 0xFF04101Fu : 0xC0061427u, sel ? 0xFF0A1D38u : 0xC0061427u, sel ? UI_AMBER : UI_EDGE_LO, 0.5f);
        if (g_box[b][0]) text_end(u, 8.0f, 109, y + 2.8f, CW - 104 - 18 - 12, g_box[b], UI_WHITE);
        else ui_text(u, UI_REGULAR, 8.0f, 109, y + 2.8f, b == B_PATCH || b == B_US ? "Not chosen (optional)" : "Choose a file...", UI_DIM);
        if (b == B_PATCH && g_kind[B_GAME] == K_OK && g_needs_patch && !g_box[b][0]) ui_text_right(u, UI_BOLD, 7.4f, CW - 24, y + 3.1f, "Needed for this disc", UI_AMBER);
        ui_text_cut(u, UI_REGULAR, 7.2f, 104, y + 15.6f, CW - 104 - 18, g_msg[b], g_kind[b] == K_OK ? UI_GREEN : g_kind[b] == K_ERROR ? UI_RED : UI_DIM);
        place(b, 12, y - 2, CW - 24, 26);
        y += 27;
    }
    static const char *const OPT[4] = { "Put a shortcut on the desktop", "Keep the build tools (750 MB): later updates are faster", "Add to Steam (Steam has to be closed)", "Also make the game file for the Android app" };
    const int *val[4] = { &g_opt_desktop, &g_opt_tools, &g_opt_steam, &g_opt_phone };
    y += 1;
    for (int i = 0; i < 4; i++) {
        const int sel = g_sel == R_DESKTOP + i;
        if (sel) ui_pick(u, 12, y - 1.5f, CW - 24, 13);
        ui_box(u, 18, y + 0.8f, 8.4f, 8.4f, 0, 0, 0, 0, 0xFF04101Fu, 0xFF0A1D38u, sel ? UI_AMBER : UI_EDGE, 0.6f);
        if (*val[i]) { ui_line(u, 20.0f, y + 5.2f, 21.8f, y + 7.2f, 1.1f, UI_GREEN); ui_line(u, 21.8f, y + 7.2f, 25.0f, y + 2.8f, 1.1f, UI_GREEN); }
        ui_text(u, UI_REGULAR, 8.4f, 32, y + 1.8f, OPT[i], sel ? UI_WHITE : UI_TEXT);
        place(R_DESKTOP + i, 12, y - 1.5f, CW - 24, 13);
        y += 13.4f;
    }
    y += 3;
    draw_button(u, R_INSTALL, 18, y, 78, done_here() ? "Play" : g_running ? "Installing..." : is_install(g_box[B_DIR]) ? "Update" : "Install", done_here() || ready());
    draw_button(u, R_QUIT, 102, y, 56, g_running ? "Stop" : "Quit", 1);
    if (g_running || g_progress_milli > 0) draw_bar(u, 170, y + 4, CW - 170 - 18, 7);
    y += 20;
    draw_log(u, y, CH - 23 - y + 1);
    if (g_pick_note[0]) { ui_text_cut(u, UI_REGULAR, 7.6f, 14, CH - 13.2f, CW - 28, g_pick_note, UI_RED); return; }
    float x = prompt(u, 14, PADI_CROSS, VK_RETURN, g_sel < B_N ? "Choose" : g_sel >= R_DESKTOP && g_sel <= R_PHONE ? "Change" : "Accept");
    if (g_input != IC_KEYS) x = prompt(u, x, PADI_START, 0, "Install");
    x = prompt(u, x, PADI_SELECT, VK_ESCAPE, "Quit");
    if (g_input == IC_KEYS && g_sel < B_N) ui_text(u, UI_REGULAR, 7.6f, x, CH - 13.2f, "You can also type or paste a path", UI_DIM);
}

static void pick_cb(void *user, const char *const *files, int filter) {
    (void)user; (void)filter;
    if (!files) { snprintf(g_pick_note, sizeof g_pick_note, "No file picker here (%s): type or paste the path instead.", SDL_GetError()); g_pick_done = 2; return; }
    if (!files[0]) { g_pick_done = 3; return; }   /* cancelled */
    snprintf(g_pick_result, sizeof g_pick_result, "%s", files[0]);
    g_pick_done = 1;
}
static void pick(int b) {
    if (g_pick_box >= 0) return;
    g_pick_box = b;
    g_pick_done = 0;
    g_pick_note[0] = 0;
    char start[PATHN];
    if (g_box[b][0]) parent_of(g_box[b], start, sizeof start);
    else snprintf(start, sizeof start, "%s", g_setup_dir[0] ? g_setup_dir : getenv("HOME") ? getenv("HOME") : "/");
    if (b == B_DIR) { SDL_ShowOpenFolderDialog(pick_cb, NULL, g_win, start, false); return; }
    static const SDL_DialogFileFilter ISO[] = { { "PSP disc images", "iso;ISO" } }, PATCH[] = { { "xdelta patches", "xdelta;XDELTA" } };
    SDL_ShowOpenFileDialog(pick_cb, NULL, g_win, b == B_PATCH ? PATCH : ISO, 1, start, false);
}

/* The game, once this window and its folder are gone (linux_sh_header.sh). */
static void play_after(const char *dir) {
    const char *p = getenv("PLUS1_RELAUNCH");
    FILE *f = p && *p ? fopen(p, "w") : NULL;
    if (!f) return;
    fprintf(f, "%s/InfinityPlus1\n", dir);
    fclose(f);
}

static job g_job;
static void *install_thread(void *arg) { (void)arg; g_result = install(&g_job); g_running = 0; return NULL; }
/* Install pressed while a box is not right: say which, and move to it (never a silent no) */
static void refuse_install(void) {
    static const char *const NAME[B_N] = { "1 (the game disc)", "2 (the English patch)", "3 (the US disc)", "4 (the install folder)" };
    int b = -1;
    if (g_kind[B_GAME] != K_OK) b = B_GAME;
    else if (!g_patch_ok) b = B_PATCH;
    else if (g_kind[B_US] == K_ERROR) b = B_US;
    else if (g_kind[B_DIR] != K_OK) b = B_DIR;
    if (b < 0) return;
    slog(1, "Cannot install yet: box %s: %s", NAME[b], g_box[b][0] ? g_msg[b] : "empty. Type or paste its path (Ctrl+V).");
    g_sel = b;
}
static void start_install(void) {
    if (g_running) return;
    if (!ready()) { refuse_install(); return; }
    memset(&g_job, 0, sizeof g_job);
    snprintf(g_job.game, PATHN, "%s", g_box[B_GAME]);
    snprintf(g_job.patch, PATHN, "%s", g_box[B_PATCH]);
    snprintf(g_job.us, PATHN, "%s", g_kind[B_US] == K_OK ? g_box[B_US] : "");
    snprintf(g_job.dir, PATHN, "%s", g_box[B_DIR]);
    g_job.needs_patch = g_needs_patch;
    g_job.shortcut = g_opt_desktop;
    g_job.keep_tools = g_opt_tools;
    g_job.steam = g_opt_steam;
    g_job.phone = g_opt_phone;
    g_job.update = g_update;
    g_result = -1;
    g_running = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, install_thread, NULL) != 0) { g_running = 0; slog(1, "Cannot start the installation."); return; }
    pthread_detach(t);
}
static void stop_install(void) { g_cancel = 1; const pid_t c = g_child; if (c > 0) kill(c, SIGTERM); }
static int activate(int row) {      /* 1: close the window */
    if (g_running) { if (row == R_QUIT) stop_install(); return 0; }
    if (row == R_QUIT) return 1;
    if (row == R_INSTALL && done_here()) { play_after(g_job.dir); return 1; }
    if (row < B_N) pick(row);
    else if (row == R_DESKTOP) g_opt_desktop ^= 1;
    else if (row == R_TOOLS) g_opt_tools ^= 1;
    else if (row == R_STEAM) g_opt_steam ^= 1;
    else if (row == R_PHONE) g_opt_phone ^= 1;
    else if (row == R_INSTALL) start_install();
    return 0;
}
static int row_at(float x, float y) {
    for (int r = 0; r < R_N; r++) if (g_at[r].w > 0 && x >= g_at[r].x && y >= g_at[r].y && x < g_at[r].x + g_at[r].w && y < g_at[r].y + g_at[r].h) return r;
    return -1;
}
/* A controller's kind, for the prompts. */
static int pad_kind(SDL_JoystickID id) {
    const char *deck = getenv("SteamDeck");
    if ((deck && deck[0] == '1') || SDL_GetGamepadVendorForID(id) == 0x28DE) return IC_DECK;
    switch (SDL_GetGamepadTypeForID(id)) {
    case SDL_GAMEPAD_TYPE_XBOX360: return IC_XBOX360;
    case SDL_GAMEPAD_TYPE_PS3: return IC_PS3;
    case SDL_GAMEPAD_TYPE_PS4: return IC_PS4;
    case SDL_GAMEPAD_TYPE_PS5: return IC_PS5;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return IC_SWITCH;
    default: return IC_XBOX;
    }
}
static void edit(int b, const char *add, int backspace) {
    if (g_running || b >= B_N) return;
    g_result = -1;
    size_t l = strlen(g_box[b]);
    if (backspace) { while (l && (g_box[b][l - 1] & 0xC0) == 0x80) l--; if (l) l--; g_box[b][l] = 0; }
    if (add) {
        char clean[PATHN];
        size_t o = 0;
        for (const char *s = add; *s && o + 1 < sizeof clean; s++) if (*s != '\n' && *s != '\r') clean[o++] = *s;
        clean[o] = 0;
        if (!strncmp(clean, "file://", 7)) memmove(clean, clean + 7, strlen(clean + 7) + 1);   /* a pasted file URL */
        snprintf(g_box[b] + l, PATHN - l, "%s", clean);
    }
    g_pick_note[0] = 0;
    recheck();
}

static int window_main(void) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) { fprintf(stderr, "setup: SDL: %s\n", SDL_GetError()); return 1; }
    char title[200];
    const char *lab = getenv("PSP2I_WINDOW_LABEL");
    snprintf(title, sizeof title, "InfinityPlus1 %s%s%s", g_update ? "Update" : "Setup", lab && *lab ? " - " : "", lab && *lab ? lab : "");
    SDL_Renderer *ren = NULL;
    if (!SDL_CreateWindowAndRenderer(title, 960, 624, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &g_win, &ren)) { fprintf(stderr, "setup: window: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderLogicalPresentation(ren, CW, CH, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture *tex = NULL;
    menu_image im = { NULL, 0, 0, 0 };
    SDL_StartTextInput(g_win);
    recheck();
    if (g_update) { start_install(); if (!g_running) g_update = 0; }
    /* developer switches (tests): PLUS1_SETUP_TRYPICK=1 opens the file picker at once; PLUS1_SETUP_SHOT=<file.ppm>
     * saves the window's picture after PLUS1_SETUP_SHOT_MS (default 3000) ms, then quits; PLUS1_SETUP_KEYS=Down,Down,Return
     * presses those keys (SDL key names), one a frame from 1 s on, through the same event handling as real keys */
    const char *shot = getenv("PLUS1_SETUP_SHOT");
    const char *sms = getenv("PLUS1_SETUP_SHOT_MS");
    const Uint64 shot_ms = sms && *sms ? (Uint64)strtoull(sms, NULL, 10) : 3000;
    const char *keys = getenv("PLUS1_SETUP_KEYS");
    if (getenv("PLUS1_SETUP_TRYPICK")) pick(B_GAME);
    const Uint64 t_start = SDL_GetTicks();
    int quit = 0;
    while (!quit) {
        SDL_Event e;
        if (keys && *keys && SDL_GetTicks() - t_start > 1000) {
            char name[40];
            size_t n = strcspn(keys, ",");
            snprintf(name, sizeof name, "%.*s", (int)(n < sizeof name ? n : sizeof name - 1), keys);
            keys += n + (keys[n] == ',');
            SDL_Event k;
            SDL_zero(k);
            k.type = SDL_EVENT_KEY_DOWN;
            k.key.windowID = SDL_GetWindowID(g_win);
            k.key.key = SDL_GetKeyFromName(name);
            k.key.down = true;
            SDL_PushEvent(&k);
        }
        while (SDL_PollEvent(&e)) {
            SDL_ConvertEventToRenderCoordinates(ren, &e);
            switch (e.type) {
            case SDL_EVENT_QUIT:
                if (g_running) stop_install();
                else quit = 1;
                break;
            case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
            case SDL_EVENT_KEY_DOWN: {
                const SDL_Keycode k = e.key.key;
                g_input = IC_KEYS;
                if (g_update) { if (k == SDLK_ESCAPE) stop_install(); break; }
                if (g_wlog) { fprintf(g_wlog, "key %s (row %d)\n", SDL_GetKeyName(k), g_sel); fflush(g_wlog); }
                const int ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0;
                if (k == SDLK_UP) g_sel = (g_sel + R_N - 1) % R_N;
                else if (k == SDLK_DOWN || k == SDLK_TAB) g_sel = (g_sel + 1) % R_N;
                else if (k == SDLK_LEFT && g_sel == R_QUIT) g_sel = R_INSTALL;
                else if (k == SDLK_RIGHT && g_sel == R_INSTALL) g_sel = R_QUIT;
                else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { if (activate(g_sel)) quit = 1; }
                else if (k == SDLK_SPACE && g_sel >= R_DESKTOP) activate(g_sel);
                else if (k == SDLK_ESCAPE) { if (!g_running) quit = 1; }
                else if (k == SDLK_BACKSPACE) edit(g_sel, NULL, 1);
                else if (k == SDLK_DELETE && g_sel < B_N && !g_running) { g_box[g_sel][0] = 0; g_result = -1; recheck(); }
                else if (ctrl && k == SDLK_V && g_sel < B_N) { char *c = SDL_GetClipboardText(); if (c) { edit(g_sel, c, 0); SDL_free(c); } }
                break;
            }
            case SDL_EVENT_TEXT_INPUT:
                if (g_update) break;
                if (g_sel < B_N && !(g_sel >= R_DESKTOP) && strcmp(e.text.text, " ") != 0) edit(g_sel, e.text.text, 0);
                else if (g_sel < B_N && !strcmp(e.text.text, " ") && g_box[g_sel][0]) edit(g_sel, " ", 0);   /* spaces in paths */
                break;
            case SDL_EVENT_MOUSE_MOTION: { const int r = row_at(e.motion.x, e.motion.y); if (r >= 0 && (e.motion.xrel != 0.0f || e.motion.yrel != 0.0f)) { g_sel = r; g_input = IC_KEYS; } break; }
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) {
                    const int r = row_at(e.button.x, e.button.y);
                    if (r >= 0) { g_sel = r; if (activate(r)) quit = 1; }
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                g_input = pad_kind(e.gbutton.which);
                if (g_update) { if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) stop_install(); break; }
                switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: g_sel = (g_sel + R_N - 1) % R_N; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: g_sel = (g_sel + 1) % R_N; break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: if (g_sel == R_QUIT) g_sel = R_INSTALL; break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: if (g_sel == R_INSTALL) g_sel = R_QUIT; break;
                case SDL_GAMEPAD_BUTTON_SOUTH: if (activate(g_sel)) quit = 1; break;
                case SDL_GAMEPAD_BUTTON_START: g_sel = R_INSTALL; if (activate(R_INSTALL)) quit = 1; break;
                case SDL_GAMEPAD_BUTTON_BACK: if (!g_running) quit = 1; break;
                default: break;
                }
                break;
            default: break;
            }
        }
        const int pd = g_pick_done;
        if (g_pick_box >= 0 && pd) {
            if (pd == 1) { snprintf(g_box[g_pick_box], PATHN, "%s", g_pick_result); g_result = -1; recheck(); }
            if (pd == 2) slog(1, "%s", g_pick_note);
            g_pick_box = -1;
            g_pick_done = 0;
        }
        static int was_running;
        if (was_running && !g_running) recheck();          /* what the folder's line says changed */
        was_running = g_running;
        if (g_update && !g_running) {
            if (g_result == 0) { play_after(g_job.dir); quit = 1; }
            else { g_update = 0; g_sel = R_INSTALL; recheck(); SDL_SetWindowTitle(g_win, "InfinityPlus1 Setup"); }   /* it failed: from here on as any setup */
        }
        {   /* the picture as large as its place in the window, at most 1920 wide */
            int ww = 0, wh = 0;
            SDL_GetWindowSizeInPixels(g_win, &ww, &wh);
            int w = ww * CH < wh * CW ? ww : wh * CW / CH;
            w = w < CW ? CW : w > 1920 ? 1920 : w;
            if (!tex || w != im.w) {
                if (tex) SDL_DestroyTexture(tex);
                free(im.px);
                im.w = w; im.h = w * CH / CW;
                im.px = (uint32_t *)calloc((size_t)im.w * (size_t)im.h, 4);
                tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, im.w, im.h);
                if (!im.px || !tex) { fprintf(stderr, "setup: picture: %s\n", SDL_GetError()); return 1; }
            }
        }
        draw(&im);
        if (shot && *shot && SDL_GetTicks() - t_start > shot_ms) {
            FILE *f = fopen(shot, "wb");
            if (f) { fprintf(f, "P6\n%d %d\n255\n", im.w, im.h); for (int i = 0; i < im.w * im.h; i++) { const uint8_t c[3] = { (uint8_t)(im.px[i] >> 16), (uint8_t)(im.px[i] >> 8), (uint8_t)im.px[i] }; fwrite(c, 1, 3, f); } fclose(f); }
            quit = 1;
        }
        SDL_UpdateTexture(tex, NULL, im.px, im.w * 4);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        SDL_Delay(25);
    }
    SDL_Quit();
    return g_result == 0 ? 0 : g_result == 1 ? 1 : 0;
}

/* ---- the command line ---- */
static int cli_main(int argc, char **argv) {
    g_cli = 1;
    job j;
    memset(&j, 0, sizeof j);
    j.shortcut = 1;
    j.keep_tools = 1;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--game") && v) { snprintf(j.game, PATHN, "%s", v); i++; }
        else if (!strcmp(a, "--patch") && v) { snprintf(j.patch, PATHN, "%s", v); i++; }
        else if (!strcmp(a, "--us") && v) { snprintf(j.us, PATHN, "%s", v); i++; }
        else if (!strcmp(a, "--dir") && v) { snprintf(j.dir, PATHN, "%s", v); i++; }
        else if (!strcmp(a, "--noshortcut")) j.shortcut = 0;
        else if (!strcmp(a, "--nobuildtools")) j.keep_tools = 0;
        else if (!strcmp(a, "--steam")) j.steam = 1;
        else if (!strcmp(a, "--android")) j.phone = 1;
        else { fprintf(stderr, "setup: unknown option %s\n", a); return 2; }
    }
    if (!j.dir[0]) { fprintf(stderr, "setup: --dir is needed\n"); return 2; }
    if (!j.game[0] && is_install(j.dir)) find_patched_iso(j.dir, j.game, PATHN);   /* an update: its own disc */
    char msg[400];
    int pok;
    const int g = check_game(j.game, &j.needs_patch, msg, sizeof msg);
    printf("game: %s\n", msg);
    const int p = check_patch(j.patch, j.game, g == K_OK, j.needs_patch, &pok, msg, sizeof msg);
    printf("patch: %s\n", msg);
    const int u = check_us(j.us, msg, sizeof msg);
    if (j.us[0]) printf("us: %s\n", msg);
    const int d = check_dir(j.dir, j.game, j.needs_patch, u == K_OK, msg, sizeof msg);
    printf("folder: %s\n", msg);
    (void)p;
    if (g != K_OK || !pok || u == K_ERROR || d != K_OK) return 2;
    return install(&j);
}

int main(int argc, char **argv) {
    char exe[PATHN];
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) { exe[n] = 0; parent_of(exe, g_self_dir, sizeof g_self_dir); }
    else snprintf(g_self_dir, sizeof g_self_dir, ".");
    if (argc >= 3 && !strcmp(argv[1], "--code-hash")) {   /* for the build script's manifest */
        FILE *f = fopen(argv[2], "rb");
        if (!f) return 1;
        fseeko(f, 0, SEEK_END);
        const long len = (long)ftello(f);
        fseeko(f, 0, SEEK_SET);
        uint8_t *b = (uint8_t *)malloc((size_t)len);
        uint64_t h;
        const int ok = b && fread(b, 1, (size_t)len, f) == (size_t)len && disc_code_hash(b, (size_t)len, 0x08804040u, 0x08DFC170u, &h) == 0;
        fclose(f);
        if (!ok) { fprintf(stderr, "not a decrypted EBOOT\n"); return 1; }
        printf("code_lo=0x08804040\ncode_hi=0x08DFC170\ncode_hash=%016llX\n", (unsigned long long)h);
        return 0;
    }
    if (load_manifest() != 0) { fprintf(stderr, "setup: this program carries no game files (payload/manifest.txt): it was not made with build_linux_setup.sh\n"); return 1; }
    const char *sd = getenv("PLUS1_SETUP_DIR");
    snprintf(g_setup_dir, sizeof g_setup_dir, "%s", sd && *sd ? sd : "");
    if (argc >= 2 && !strcmp(argv[1], "--install")) return cli_main(argc, argv);
    const char *home = getenv("HOME");
    snprintf(g_box[B_DIR], PATHN, "%s/Games/InfinityPlus1", home ? home : "");
    if (argc >= 4 && !strcmp(argv[1], "--update") && !strcmp(argv[2], "--dir")) {
        char tools[PATHN];
        snprintf(g_box[B_DIR], PATHN, "%s", argv[3]);
        snprintf(tools, sizeof tools, "%s/build/zig", argv[3]);
        g_opt_desktop = 0;
        g_opt_tools = dir_exists(tools);
        snprintf(tools, sizeof tools, "%s/" PHONE_FILE, argv[3]);
        g_opt_phone = file_exists(tools);          /* made before: kept up to date */
        g_update = 1;
    } else if (g_setup_dir[0]) fill_from(g_setup_dir, g_box);
    /* the window's log, for the player and for bug reports: what it found, keys pressed, every message */
    if (home && *home) {
        char d[1100];
        snprintf(d, sizeof d, "%s/.local/state/InfinityPlus1", home);
        if (mkdirs(d) == 0) {
            snprintf(g_wlog_path, sizeof g_wlog_path, "%s/setup_window_log.txt", d);
            g_wlog = fopen(g_wlog_path, "a");
        }
    }
    if (g_wlog) {
        const time_t t = time(NULL);
        char when[40];
        strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&t));
        fprintf(g_wlog, "---- InfinityPlus1-Setup window %s (" PLUS1_VERSION ", game build %s)\nlooked for discs in: %s\n", when, g_built, g_setup_dir[0] ? g_setup_dir : "(nowhere)");
        recheck();
        for (int b = 0; b < B_N; b++) fprintf(g_wlog, "box %d: %s\n       %s\n", b + 1, g_box[b][0] ? g_box[b] : "-", g_msg[b]);
        fflush(g_wlog);
        slog(0, "This window's log: %s", g_wlog_path);
    }
    const int r = window_main();
    if (g_wlog) { fprintf(g_wlog, "window closed\n"); fclose(g_wlog); }
    return r;
}
