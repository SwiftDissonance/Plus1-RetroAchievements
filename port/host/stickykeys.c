/* The Sticky Keys shortcut while the game has the focus (stickykeys.h).
 * SystemParametersInfo with fWinIni 0 changes the setting for this Windows session only: nothing is
 * written to the user's profile, so even a game killed before it could restore leaves the saved
 * setting as it was (a sign-out brings it back).
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#include "stickykeys.h"
#include "gamelog.h"

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>

static CRITICAL_SECTION g_lock;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static int g_changed;

static BOOL CALLBACK init_lock(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_lock); return TRUE; }

static void apply(int focus) {
    InitOnceExecuteOnce(&g_once, init_lock, NULL, NULL);
    EnterCriticalSection(&g_lock);
    STICKYKEYS sk = { sizeof sk, 0 };
    if (SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof sk, &sk, 0)) {
        const int was = g_changed;
        const uint32_t want = focus ? sticky_focus(sk.dwFlags, &g_changed) : sticky_restore(sk.dwFlags, &g_changed);
        if (want != sk.dwFlags) {
            sk.dwFlags = want;
            const BOOL ok = SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof sk, &sk, 0);   /* 0: this session only */
            if (!ok) g_changed = was;
            fprintf(stderr, "stickykeys: the Shift x5 shortcut %s%s\n", focus ? "switched off while the game has the focus" : "restored",
                    ok ? "" : " FAILED");
            gamelog_note("[keys] Sticky Keys shortcut (Shift x5) %s%s", focus ? "off while the game has the focus" : "restored to the user's setting",
                         ok ? "" : " (Windows refused)");
        }
    }
    LeaveCriticalSection(&g_lock);
}

void stickykeys_focus(int active) { apply(active != 0); }
void stickykeys_restore(void) { apply(0); }
#else
void stickykeys_focus(int active) { (void)active; }
void stickykeys_restore(void) {}
#endif
