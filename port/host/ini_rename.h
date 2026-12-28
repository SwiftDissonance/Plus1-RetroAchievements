/* The settings files were renamed after the project (psp2i_display.ini -> Plus1.ini,
 * psp2i_online.ini -> Plus1_online.ini). A copy that finds the old file and not the new one renames
 * it, so no setting is lost; with both there, the new one is used and the old one is left alone.
 * Writes what it did into msg (empty: nothing to say).
 *
 * MIT License (see LICENSE at the repository root).
 */
#ifndef PSP2I_INI_RENAME_H
#define PSP2I_INI_RENAME_H

#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#endif

static inline int ini_exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static inline void ini_rename_old(const char *dir, const char *old_name, const char *new_name, char *msg, size_t cap) {
    char from[800], to[800];
    msg[0] = 0;
    snprintf(from, sizeof from, "%s/%s", dir, old_name);
    snprintf(to, sizeof to, "%s/%s", dir, new_name);
    if (!ini_exists(from)) return;
    if (ini_exists(to)) {
        snprintf(msg, cap, "settings: %s is used; the old %s beside it was left as it is (delete it when you like)", new_name, old_name);
        return;
    }
#ifdef _WIN32
    const int ok = MoveFileExA(from, to, MOVEFILE_WRITE_THROUGH) != 0;
#else
    const int ok = rename(from, to) == 0;
#endif
    if (ok) snprintf(msg, cap, "settings: renamed %s to %s (the new name; every setting kept)", old_name, new_name);
    else snprintf(msg, cap, "settings: could not rename %s to %s: rename it by hand (until then the defaults are used)", old_name, new_name);
}

#endif
