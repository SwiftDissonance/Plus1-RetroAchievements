/* test_dlc_notice.c: when a save's missing DLC item files are told, and in which words (host/dlc_notice.c),
 * on a made-up item check. Ours, MIT. */
#include "dlc_notice.h"
#include "gamelog.h"
#include "notice.h"

#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#  include <direct.h>
#  define make_dir(p) _mkdir(p)
#  define remove_dir(p) _rmdir(p)
#  define WHERE "GameData\\ms\\PSP\\GAME."
#else
#  include <sys/stat.h>
#  include <unistd.h>
#  define make_dir(p) mkdir(p, 0777)
#  define remove_dir(p) rmdir(p)
#  define WHERE "GameData/ms/PSP/GAME."
#endif

#define CHECK 0x08CBDD70u
#define A "NPJH50043"
#define B "NPJH50332"
#define MISS(dir, file) "sceIoOpen(ms0:/PSP/GAME/" dir "/" file ", 0x40000001) -> not found"
#define ROOT "test_dlc_notice_ms"

static int checks, failures, posts, logs;
static char shown[300], logged[600];

void notice_post(const char *text, unsigned ms) {
    posts++;
    snprintf(shown, sizeof shown, "%s", text);
    if (ms < 10000) { failures++; printf("FAIL shown for %u ms only\n", ms); }
}
void gamelog_note(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(logged, sizeof logged, fmt, ap);
    va_end(ap);
    logs++;
}

static const char *const *g_lines;
static void item_check(void) { for (int i = 0; g_lines[i]; i++) dlc_notice_line(g_lines[i]); }

/* the check with these log lines: `want` on screen (NULL: nothing), `count` in the log */
static void run(const char *what, const char *const *lines, const char *want, const char *count) {
    posts = logs = 0;
    shown[0] = logged[0] = '\0';
    g_lines = lines;
    psp_hook_find(CHECK)(item_check);
    const int ok = want ? posts == 1 && logs == 1 && !strcmp(shown, want) && strstr(logged, want) && strstr(logged, count)
                        : posts == 0 && logs == 0;
    checks++;
    if (!ok) { failures++; printf("FAIL %s: %d \"%s\" / \"%s\"\n", what, posts, shown, logged); }
}
#define L(...) (const char *const[]){ __VA_ARGS__, NULL }

int main(void) {
    remove_dir(ROOT "/PSP/GAME/" A); remove_dir(ROOT "/PSP/GAME/" B);
    make_dir(ROOT); make_dir(ROOT "/PSP"); make_dir(ROOT "/PSP/GAME");
    psp_io_set_ms_root(ROOT);
    dlc_notice_init();
    checks++;
    if (!psp_hook_find(CHECK)) { printf("FAIL the item check is not hooked\n"); return 1; }

    run("nothing wrong", L("sceIoOpen(ms0:/PSP/GAME/" A "/ITM01036013.EDAT, 0x40000001)"), NULL, NULL);
    run("other missing files", L(MISS(A, "PDR0001.EDAT"), MISS(B, "DLM0001.EDAT"), MISS("NPJH99999", "ITM01036013.EDAT"),
        "sceIoDopen(ms0:/PSP/GAME/" A "/) -> not found",
        "sceIoOpen(ms0:/PSP/SAVEDATA/NPJH50332EI/MEDIA.FPB, 0x40000001) -> not found"), NULL, NULL);
    dlc_notice_line(MISS(A, "ITM01036013.EDAT"));
    run("an item file missed outside the check", L("sceIoDopen(ms0:/PSP/GAME/" A "/)"), NULL, NULL);

    run("one folder", L(MISS(A, "ITM01036013.EDAT"), MISS(A, "ITM01036013.EDAT"), MISS(A, "ITM01036013.EDAT")),
        "This save uses DLC items, but the DLC is not installed. Put " A " in " WHERE, "(1 item file not found)");
    run("the same again", L(MISS(A, "ITM01036013.EDAT")), NULL, NULL);
    run("both folders", L(MISS(A, "ITM01036013.EDAT"), MISS(B, "ITM05063013.EDAT")),
        "This save uses DLC items, but the DLC is not installed. Put " A " and " B " in " WHERE, "(2 item files not found)");
    run("fewer of them", L(MISS(B, "ITM05063013.EDAT")), NULL, NULL);

    make_dir(ROOT "/PSP/GAME/" B);
    run("a folder with a file missing", L(MISS(B, "ITM05064013.EDAT")),
        "This save uses DLC items, but some of the DLC is missing. Put " B " in " WHERE, "(1 item file not found)");
    run("one folder there, one not", L(MISS(B, "ITM05065013.EDAT"), MISS(A, "ITM01038013.EDAT")),
        "This save uses DLC items, but some of the DLC is missing. Put " A " and " B " in " WHERE, "(2 item files not found)");

    remove_dir(ROOT "/PSP/GAME/" B); remove_dir(ROOT "/PSP/GAME"); remove_dir(ROOT "/PSP"); remove_dir(ROOT);
    printf("test_dlc_notice: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
