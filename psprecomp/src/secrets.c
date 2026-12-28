/* See secrets.h. No allocation and no locks: this runs inside the crash handler.
 * MIT License (see LICENSE at the repository root). */
#include "psprecomp/secrets.h"

#include <string.h>

#define MAX_FORMS 64
static uint8_t g_form[MAX_FORMS][16];
static int g_forms, g_game;
static uint8_t g_first[256];   /* the first bytes of the forms: most positions are skipped by this */

static void add_form(const uint8_t k[16]) {
    for (int i = 0; i < g_forms; i++) if (!memcmp(g_form[i], k, 16)) return;
    if (g_forms == MAX_FORMS) return;
    memcpy(g_form[g_forms++], k, 16);
    g_first[k[0]] = 1;
}

void psp_secret_add(const uint8_t key[16], int game) {
    uint8_t r[16];
    int any = 0;
    for (int i = 0; i < 16; i++) any |= key[i];
    if (!any) return;
    for (int i = 0; i < 16; i++) r[i] = key[i ^ 3];
    add_form(key);
    add_form(r);
    if (game) g_game = 1;
}

int psp_secret_game_known(void) { return g_game; }

void psp_secret_forget(void) {
    memset(g_form, 0, sizeof g_form);
    memset(g_first, 0, sizeof g_first);
    g_forms = g_game = 0;
}

unsigned psp_secret_copy(uint8_t *dst, const uint8_t *src, size_t len, size_t before, size_t after) {
    unsigned hits = 0;
    if (dst != src) memmove(dst, src, len);
    if (!g_forms || !len) return 0;
    if (before > 15) before = 15;
    if (after > 15) after = 15;
    const uint8_t *const lo = src - before, *const hi = src + len + after;
    for (const uint8_t *p = lo; p + 16 <= hi; p++) {
        if (!g_first[*p]) continue;
        for (int i = 0; i < g_forms; i++) {
            if (memcmp(p, g_form[i], 16)) continue;
            hits++;
            for (int b = 0; b < 16; b++)
                if (p + b >= src && p + b < src + len) dst[p + b - src] = 0;
            break;
        }
    }
    return hits;
}
