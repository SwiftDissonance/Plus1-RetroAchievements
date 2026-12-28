/* "Make game data from disc" (docs/server-admin.md "The game's data"): the four files the server
 * reads from the game, made again from the owner's own disc image while the server runs.
 *
 * Reading the disc takes seconds, so a worker thread does it, into a folder of its own
 * (gamedata.new in the data folder): the server keeps serving the players meanwhile. When the
 * worker is done, the server's own thread (housekeeping, gamedata_poll) moves the four files into
 * place and reads them again, as a restart would, and says so in the log. A make that fails leaves
 * the old files as they were. droptables.txt (the saved changes) is not one of the four.
 *
 * The worker touches nothing of the server: it has its own copy of the paths, and its result.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"
#include "psp2i_gamedata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define make_dir(p) _mkdir(p)
#define remove_dir(p) _rmdir(p)
#else
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#define make_dir(p) mkdir(p, 0755)
#define remove_dir(p) rmdir(p)
#endif

static const char *const FILES[] = { "items.txt", "droptables_game.bin", "enemies.txt", "areas.txt" };
#define NFILES 4

struct gd_job {
    char disc[P2S_PATH_MAX], tmp[P2S_PATH_MAX + 32], by[40];
    int items, tables;            /* the worker's result: counts, or -1 */
    char err[300];
    volatile long done;           /* set last by the worker */
#ifdef _WIN32
    HANDLE th;
#else
    pthread_t th;
#endif
};

static const char *data_dir(const p2s_server *s) { return s->cfg.data_dir[0] ? s->cfg.data_dir : "."; }

int p2s_gamedata_have(p2s_server *s) {
    int n = 0;
    for (int i = 0; i < NFILES; i++) {
        char p[P2S_PATH_MAX + 32];
        snprintf(p, sizeof p, "%s/%s", data_dir(s), FILES[i]);
        FILE *f = fopen(p, "rb");
        if (f) { fclose(f); n++; }
    }
    return n;
}

int p2s_gamedata_state(p2s_server *s, uint32_t *seq, char *out, size_t cap) {
    if (seq) *seq = s->gd_seq;
    if (out && cap) snprintf(out, cap, "%s", s->gd_msg);
    return s->gd ? 1 : 0;
}

static void clean_tmp(const char *tmp) {
    char p[P2S_PATH_MAX + 64];
    for (int i = 0; i < NFILES; i++) { snprintf(p, sizeof p, "%s/%s", tmp, FILES[i]); remove(p); }
    remove_dir(tmp);
}

#ifdef _WIN32
static DWORD WINAPI worker(LPVOID arg) {
#else
static void *worker(void *arg) {
#endif
    struct gd_job *j = (struct gd_job *)arg;
    char p[P2S_PATH_MAX + 64];
    snprintf(p, sizeof p, "%s/items.txt", j->tmp);
    j->items = p2g_write_items(j->disc, p, j->err, sizeof j->err);
    j->tables = j->items < 0 ? -1 : p2g_write_droptables(j->disc, j->tmp, j->err, sizeof j->err);
#ifdef _WIN32
    InterlockedExchange(&j->done, 1);
    return 0;
#else
    __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    return NULL;
#endif
}

static void join(struct gd_job *j) {
#ifdef _WIN32
    WaitForSingleObject(j->th, INFINITE);
    CloseHandle(j->th);
#else
    pthread_join(j->th, NULL);
#endif
}

static void finish(p2s_server *s, const char *msg, int ok) {
    snprintf(s->gd_msg, sizeof s->gd_msg, "%s", msg);
    s->gd_ok = ok;
    s->gd_seq++;
}

int p2s_gamedata_make(p2s_server *s, const char *by, int overwrite, char *out, size_t cap) {
    const char *disc = s->cfg.disc;
    char id[16] = "";
    if (s->gd) { snprintf(out, cap, "The game data is being made from the disc already: the log says when it is done."); return -1; }
    if (!disc[0]) {
        snprintf(out, cap, "No disc image: put the game's .iso in the server's folder (or the game's), or name it in Plus1_server.ini (disc = ...), then restart the server.");
        admin_audit(s, by, "game data", "", 0, "no disc image");
        return -1;
    }
    if (p2g_disc_id(disc, id, sizeof id) != 0 || strcmp(id, P2G_DISC_ID)) {
        snprintf(out, cap, "%s is not the PSP2i disc (%s).", disc, id[0] ? id : "no disc ID");
        admin_audit(s, by, "game data", disc, 0, "not the PSP2i disc");
        return -1;
    }
    if (!overwrite && p2s_gamedata_have(s)) {
        snprintf(out, cap, "The game data is there already (items.txt, droptables_game.bin, enemies.txt, areas.txt). Make it again from %s? "
                           "Saved drop-table changes (droptables.txt) stay.", disc);
        return 2;
    }
    struct gd_job *j = (struct gd_job *)calloc(1, sizeof *j);
    if (!j) { snprintf(out, cap, "Out of memory."); return -1; }
    snprintf(j->disc, sizeof j->disc, "%s", disc);
    snprintf(j->tmp, sizeof j->tmp, "%s/gamedata.new", data_dir(s));
    snprintf(j->by, sizeof j->by, "%s", by ? by : "");
    make_dir(data_dir(s));
    clean_tmp(j->tmp);
    make_dir(j->tmp);
#ifdef _WIN32
    j->th = CreateThread(NULL, 0, worker, j, 0, NULL);
    const int started = j->th != NULL;
#else
    const int started = pthread_create(&j->th, NULL, worker, j) == 0;
#endif
    if (!started) { free(j); snprintf(out, cap, "Could not start making the game data."); return -1; }
    s->gd = j;
    snprintf(out, cap, "Making the game data from %s: the server keeps running; the log says when it is done.", disc);
    slog(s, 0, "game data: making it from %s (asked by %s)", disc, j->by);
    return 1;
}

/* every housekeeping round: a finished make is moved into place and read again, here, on the
 * server's own thread */
void gamedata_poll(p2s_server *s) {
    struct gd_job *j = s->gd;
    if (!j) return;
#ifdef _WIN32
    if (!InterlockedCompareExchange(&j->done, 0, 0)) return;
#else
    if (!__atomic_load_n(&j->done, __ATOMIC_ACQUIRE)) return;
#endif
    join(j);
    s->gd = NULL;
    int ok = j->items >= 0 && j->tables >= 0;
    char p[P2S_PATH_MAX + 64], q[P2S_PATH_MAX + 64], msg[600];
    for (int i = 0; ok && i < NFILES; i++) {          /* all four made: into place */
        snprintf(p, sizeof p, "%s/%s", j->tmp, FILES[i]);
        snprintf(q, sizeof q, "%s/%s", data_dir(s), FILES[i]);
        remove(q);
        if (rename(p, q) != 0) { ok = 0; snprintf(j->err, sizeof j->err, "could not put %s in the data folder", FILES[i]); }
    }
    clean_tmp(j->tmp);
    if (!ok) {
        snprintf(msg, sizeof msg, "Game data: not made from %s: %s.", j->disc, j->err);
        admin_audit(s, j->by, "game data", j->disc, 0, j->err);
    } else {
        spawn_load_items(s);              /* as a restart reads them */
        droptables_reload_game(s);
        snprintf(msg, sizeof msg, "Game data: done. %d item names, %d drop tables, the enemy and area names from %s; "
                                  "the Item spawner and Drop tables have them now.", j->items, j->tables, j->disc);
        char d[60];
        snprintf(d, sizeof d, "%d items, %d tables", j->items, j->tables);
        admin_audit(s, j->by, "game data", j->disc, 1, d);
    }
    slog(s, ok ? 0 : 1, "%s", msg);
    finish(s, msg, ok);
    free(j);
}

/* the server stops: a make still running is waited for (seconds), and its files left out */
void gamedata_free(p2s_server *s) {
    struct gd_job *j = s->gd;
    if (!j) return;
    join(j);
    clean_tmp(j->tmp);
    free(j);
    s->gd = NULL;
}
