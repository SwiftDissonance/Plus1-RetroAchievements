#include "dlc_notice.h"
#include "gamelog.h"
#include "notice.h"

#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define FN_ITEM_CHECK 0x08CBDD70u   /* lists the character's downloaded items (300 at most) and reads each one's file */
#define SHOWN_MS 20000

#ifdef _WIN32
#  define GAME_DIR "GameData\\ms\\PSP\\GAME"
#else
#  define GAME_DIR "GameData/ms/PSP/GAME"
#endif

static const char *const FOLDER[2] = { "NPJH50043", "NPJH50332" };

#define MAX_FILES 300
typedef struct { char name[MAX_FILES][24]; int folder[MAX_FILES]; int n; } file_set;
static file_set g_missing, g_told;
static int g_checking;

static int has(const file_set *s, int folder, const char *name) {
    for (int i = 0; i < s->n; i++) if (s->folder[i] == folder && !strcmp(s->name[i], name)) return 1;
    return 0;
}

void dlc_notice_line(const char *line) {
    char folder[16], name[24];
    if (!g_checking || !strstr(line, ") -> not found")) return;
    if (sscanf(line, "sceIoOpen(ms0:/PSP/GAME/%15[A-Z0-9]/%23[A-Z0-9.],", folder, name) != 2) return;
    const size_t len = strlen(name);
    if (strncmp(name, "ITM", 3) || len < 5 || strcmp(name + len - 5, ".EDAT")) return;
    for (int f = 0; f < 2; f++) {
        if (strcmp(folder, FOLDER[f]) || has(&g_missing, f, name) || g_missing.n >= MAX_FILES) continue;
        g_missing.folder[g_missing.n] = f;
        snprintf(g_missing.name[g_missing.n++], sizeof g_missing.name[0], "%s", name);
    }
}

static int folder_there(int f) {
    char guest[64], host[1100];
    struct stat st;
    snprintf(guest, sizeof guest, "ms0:/PSP/GAME/%s", FOLDER[f]);
    psp_io_host_path(guest, host, sizeof host);
    return stat(host, &st) == 0 && (st.st_mode & S_IFDIR);
}

static void tell_missing(void) {
    int lacks[2] = { 0, 0 }, news = 0;
    for (int i = 0; i < g_missing.n; i++) {
        lacks[g_missing.folder[i]] = 1;
        news |= !has(&g_told, g_missing.folder[i], g_missing.name[i]);
    }
    if (!news) return;                       /* the check runs again with a new area: the same files are told once */
    g_told = g_missing;
    const int some = (lacks[0] && folder_there(0)) || (lacks[1] && folder_there(1));
    char text[256];
    snprintf(text, sizeof text, "This save uses DLC items, but %s. Put %s%s%s in " GAME_DIR ".",
             some ? "some of the DLC is missing" : "the DLC is not installed",
             lacks[0] ? FOLDER[0] : "", lacks[0] && lacks[1] ? " and " : "", lacks[1] ? FOLDER[1] : "");
    notice_post(text, SHOWN_MS);
    gamelog_note("dlc: %s (%d item file%s not found)", text, g_missing.n, g_missing.n == 1 ? "" : "s");
}

static void hook_item_check(void (*original)(void)) {
    g_missing.n = 0;
    g_checking = 1;
    original();
    g_checking = 0;
    tell_missing();
}

void dlc_notice_init(void) { psp_hook_set(FN_ITEM_CHECK, hook_item_check); }
