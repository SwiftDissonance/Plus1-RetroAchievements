/* infinityplus1-server (target psp2i-server): the server as a console program.
 *
 *   infinityplus1-server [--config FILE] [--port N] [--bind ADDRESS] [--max-players N] [--lobby-rooms N]
 *                [--health SECONDS] [--data DIR] [--disc GAME.iso] [--verbose]
 *
 * Settings come from Plus1_server.ini in the current folder (or --config), then the options.
 * Commands are typed on stdin (/help lists them; docs/server-admin.md). Ctrl+C or /shutdown
 * stops the server.
 *
 * MIT License (see LICENSE at the repository root).
 */
#include "psp2i_server.h"
#include "psp2i_gamedata.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void log_line(void *ctx, int level, const char *line) {
    (void)ctx;
    fprintf(level == 1 ? stderr : stdout, "%s%s\n", level == 1 ? "warning: " : "", line);
    fflush(level == 1 ? stderr : stdout);
}

/* ---- Commands from stdin: a reader thread hands whole lines to the server's thread. ---- */

#define LINES 16
static char g_lines[LINES][1024];
static int g_head, g_tail, g_eof;
#ifdef _WIN32
static CRITICAL_SECTION g_lock;
static void lock(void) { EnterCriticalSection(&g_lock); }
static void unlock(void) { LeaveCriticalSection(&g_lock); }
#else
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static void lock(void) { pthread_mutex_lock(&g_lock); }
static void unlock(void) { pthread_mutex_unlock(&g_lock); }
#endif

#ifdef _WIN32
static DWORD WINAPI reader(LPVOID arg)
#else
static void *reader(void *arg)
#endif
{
    (void)arg;
    char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        for (;;) {
            lock();
            const int full = (g_tail + 1) % LINES == g_head;
            if (!full) {
                snprintf(g_lines[g_tail], sizeof g_lines[g_tail], "%s", line);
                g_tail = (g_tail + 1) % LINES;
            }
            unlock();
            if (!full) break;
#ifdef _WIN32
            Sleep(20);
#else
            struct timespec t = { 0, 20000000L };
            nanosleep(&t, NULL);
#endif
        }
    }
    lock();
    g_eof = 1;
    unlock();
    return 0;
}

static int take_line(char *out, size_t cap) {
    lock();
    const int have = g_head != g_tail;
    if (have) {
        snprintf(out, cap, "%s", g_lines[g_head]);
        g_head = (g_head + 1) % LINES;
    }
    unlock();
    return have;
}

static void usage(void) {
    printf("infinityplus1-server: the InfinityPlus1 online server\n"
           "  --config FILE      settings file (default: Plus1_server.ini, if present)\n"
           "  --port N           UDP port (default 29001)\n"
           "  --bind ADDRESS     listen on one address only\n"
           "  --max-players N    1-4000 (default 100)\n"
           "  --lobby-rooms N    the most lobby rooms of 12 (default 32)\n"
           "  --health SECONDS   a health line in the log this often (default 60, 0: none)\n"
           "  --data DIR         the data folder: texts, pictures, bans.txt, audit.log (default: server_data)\n"
           "  --disc GAME.iso    your PSP2i disc image: the item names and drop tables (items.txt,\n"
           "                     droptables_game.bin, enemies.txt, areas.txt in the data folder)\n"
           "                     are made\n"
           "                     from it when missing (docs/server-admin.md, \"The game's data\")\n"
           "  --verbose          log every room event\n"
           "Type /help while it runs for the commands.\n");
}

#ifdef _WIN32
/* Installs used to have this exe beside the game, where it kept its settings file and server_data\;
 * it now sits in the install's server\ folder. Started there (the folder it is in, called server,
 * with InfinityPlus1.exe one up) without its own ini and data, it moves the old ones in, once:
 * the setup does this too, this is for an update copied by hand. */
static void move_from_beside_game(void) {
    char exe[MAX_PATH], cwd[MAX_PATH], up[MAX_PATH + 40], from[MAX_PATH + 40], to[MAX_PATH + 40];
    const DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH || !GetCurrentDirectoryA(MAX_PATH, cwd)) return;
    char *slash = strrchr(exe, '\\');
    if (!slash) return;
    *slash = 0;                                               /* the exe's folder */
    if (_stricmp(exe, cwd)) return;                           /* started somewhere else: leave it */
    slash = strrchr(exe, '\\');
    if (!slash || _stricmp(slash + 1, "server")) return;
    snprintf(up, sizeof up, "%.*s", (int)(slash - exe), exe);
    snprintf(from, sizeof from, "%s\\InfinityPlus1.exe", up);
    if (GetFileAttributesA(from) == INVALID_FILE_ATTRIBUTES) return;
    static const char *const KEEP[] = { "psp2i_server.ini", "server_data" };
    for (size_t i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) {
        snprintf(from, sizeof from, "%s\\%s", up, KEEP[i]);
        snprintf(to, sizeof to, "%s\\%s", cwd, KEEP[i]);
        if (GetFileAttributesA(from) == INVALID_FILE_ATTRIBUTES || GetFileAttributesA(to) != INVALID_FILE_ATTRIBUTES) continue;
        if (MoveFileExA(from, to, MOVEFILE_WRITE_THROUGH)) printf("moved %s from beside the game into %s\n", KEEP[i], cwd);
        else fprintf(stderr, "warning: could not move %s into %s (error %lu): move it by hand\n", from, cwd, GetLastError());
    }
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
    move_from_beside_game();
#endif
    p2s_config cfg;
    p2s_config_defaults(&cfg);
    const char *config = NULL;
    int verbose = 0;
    const char *disc = NULL;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--config") && i + 1 < argc) config = argv[++i];
    char err[300];
    if (!config) {   /* psp2i_server.ini -> Plus1_server.ini (p2s_config_rename_old) */
        char msg[300];
        const int r = p2s_config_rename_old("psp2i_server.ini", "Plus1_server.ini", msg, sizeof msg);
        if (r < 0) fprintf(stderr, "warning: %s\n", msg);
        else if (r) printf("%s\n", msg);
        const int w = r < 0 ? 1 : p2s_config_write_default("Plus1_server.ini");   /* first start: every setting, explained (never beside an old one it could not rename) */
        if (w == 0) printf("settings: made Plus1_server.ini (every setting at its default, explained; remove a # to change one)\n");
        else if (w < 0) fprintf(stderr, "warning: could not write Plus1_server.ini here: the defaults are used\n");
    }
    if (p2s_config_load(&cfg, config ? config : "Plus1_server.ini", err, sizeof err) != 0) {
        if (config) { fprintf(stderr, "%s\n", err); return 1; }
    } else if (err[0]) fprintf(stderr, "warning: %s\n", err);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--config") && v) i++;
        else if (!strcmp(a, "--port") && v) { cfg.port = (uint16_t)atoi(v); i++; }
        else if (!strcmp(a, "--bind") && v) { snprintf(cfg.bind_addr, sizeof cfg.bind_addr, "%s", v); i++; }
        else if (!strcmp(a, "--max-players") && v) { cfg.max_players = atoi(v); i++; }
        else if (!strcmp(a, "--lobby-rooms") && v) { cfg.lobby_rooms_max = atoi(v); i++; }
        else if (!strcmp(a, "--health") && v) { cfg.health_s = atoi(v); i++; }
        else if (!strcmp(a, "--data") && v) { snprintf(cfg.data_dir, sizeof cfg.data_dir, "%s", v); i++; }
        else if (!strcmp(a, "--disc") && v) { disc = v; i++; }
        else if (!strcmp(a, "--verbose")) verbose = 1;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else { fprintf(stderr, "unknown option %s (--help lists them)\n", a); return 1; }
    }
    p2s_config_check(&cfg);
    /* the disc for "Make game data from disc" (/gamedata): --disc, the ini's disc =, or as the game
     * finds its own: in this program's folder or the one above (an install's server\), then here */
    if (disc) snprintf(cfg.disc, sizeof cfg.disc, "%s", disc);
    if (!cfg.disc[0]) {
        char dir[600] = ".";
#ifdef _WIN32
        GetModuleFileNameA(NULL, dir, sizeof dir);
        char *slash = strrchr(dir, '\\');
        if (slash) *slash = '\0';
#elif defined(__linux__)
        const ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);   /* this program's folder, as on Windows */
        if (n > 0) {
            dir[n] = '\0';
            char *slash = strrchr(dir, '/');
            if (slash && slash != dir) *slash = '\0';
            else snprintf(dir, sizeof dir, ".");
        } else snprintf(dir, sizeof dir, ".");
#endif
        char up[620];
        snprintf(up, sizeof up, "%s/..", dir);
        if (p2g_find_disc(dir, cfg.disc, sizeof cfg.disc) && p2g_find_disc(up, cfg.disc, sizeof cfg.disc)) p2g_find_disc(".", cfg.disc, sizeof cfg.disc);
    }
    if (cfg.disc[0]) printf("game disc: %s (/gamedata makes the item names and drop tables from it)\n", cfg.disc);
    if (disc) {   /* the item names, once: from the owner's own disc */
        char items[P2S_PATH_MAX + 16];
        snprintf(items, sizeof items, "%s/items.txt", cfg.data_dir[0] ? cfg.data_dir : ".");
        FILE *have = fopen(items, "rb");
        if (have) fclose(have);
        else {
#ifdef _WIN32
            CreateDirectoryA(cfg.data_dir[0] ? cfg.data_dir : ".", NULL);
#else
            mkdir(cfg.data_dir[0] ? cfg.data_dir : ".", 0755);
#endif
            const int n = p2g_write_items(disc, items, err, sizeof err);
            if (n < 0) fprintf(stderr, "warning: no item names from %s: %s\n", disc, err);
            else printf("%d item names from %s in %s\n", n, disc, items);
        }
        /* areas.txt came later: a data folder without it gets the tables made again */
        snprintf(items, sizeof items, "%s/droptables_game.bin", cfg.data_dir[0] ? cfg.data_dir : ".");
        have = fopen(items, "rb");
        if (have) {
            fclose(have);
            snprintf(items, sizeof items, "%s/areas.txt", cfg.data_dir[0] ? cfg.data_dir : ".");
            have = fopen(items, "rb");
        }
        if (have) fclose(have);
        else {
            const int n = p2g_write_droptables(disc, cfg.data_dir[0] ? cfg.data_dir : ".", err, sizeof err);
            if (n < 0) fprintf(stderr, "warning: no drop tables from %s: %s\n", disc, err);
            else printf("%d drop tables, the enemy and area names from %s in %s\n", n, disc, cfg.data_dir[0] ? cfg.data_dir : ".");
        }
    }
    p2s_server *s = p2s_start(&cfg, err, sizeof err);
    if (!s) { fprintf(stderr, "the server did not start: %s\n", err); return 1; }
    p2s_set_log(s, log_line, NULL, verbose ? 2 : 1);
    printf("InfinityPlus1 server \"%s\" on UDP port %u%s%s: up to %d players (+%d spare connections), %d lobby rooms of %d; "
           "data in %s\n",
           cfg.server_name, cfg.port, cfg.bind_addr[0] ? ", address " : "", cfg.bind_addr, cfg.max_players,
           cfg.spare_slots, cfg.lobby_rooms_max, cfg.lobby_room_size, cfg.data_dir);
    printf("Type /help for the commands; Ctrl+C or /shutdown stops it.\n");
    fflush(stdout);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
#ifdef _WIN32
    InitializeCriticalSection(&g_lock);
    HANDLE th = CreateThread(NULL, 0, reader, NULL, 0, NULL);
    if (th) CloseHandle(th);
#else
    pthread_t th;
    if (pthread_create(&th, NULL, reader, NULL) == 0) pthread_detach(th);
#endif
    static char answer[64 * 1024];
    char line[1024];
    while (!g_stop && !p2s_stop_requested(s)) {
        if (p2s_service(s, 50) < 0) { fprintf(stderr, "network error\n"); break; }
        while (take_line(line, sizeof line)) {
            const char *p = line;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (!*p) continue;
            p2s_command(s, "console", p, answer, sizeof answer);
            printf("%s\n", answer);
            fflush(stdout);
        }
    }
    printf("stopping\n");
    fflush(stdout);
    p2s_stop(s);
#ifndef _WIN32
    /* The reader thread may sit in fgets(stdin) holding stdin's lock, and glibc's exit() waits for
     * that lock (seen in WSL: the server hung after "stopping" until stdin closed). Everything is
     * written by now: flush and leave without exit()'s stream walk. */
    fflush(stdout);
    fflush(stderr);
    _exit(0);
#endif
    return 0;
}
