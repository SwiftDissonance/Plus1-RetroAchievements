/* Text fixes: game texts the English fan translation left in Japanese, replaced
 * in guest memory right after the EBOOT is loaded, with our own English words.
 *
 * Each fix names a UTF-16 string in the EBOOT's data by its address, the exact
 * Japanese it must hold (checked first: another EBOOT, or a later patch that
 * already changed it, is left alone) and our English, written into the same slot
 * (never longer: the slot ends where the next datum starts). No Sega text and no
 * fan-translation text is in this file: only the Japanese we check for (as
 * UTF-16 code points) and our own English.
 *
 * Ours (online-missions), MIT. */
#include "text_fix.h"
#include "gamelog.h"

#include <psprecomp/mem.h>
#include <stdio.h>
#include <stdint.h>

typedef struct {
    uint32_t addr;          /* guest address of the UTF-16 string */
    uint32_t slot;          /* bytes up to the next datum (terminator included) */
    const uint16_t *jp;     /* what must be there, 0-terminated */
    const char *en;         /* ours, ASCII */
    const char *what;
} text_fix;

/* The Internet Multi Mode server list ("Select a matching server"): its bottom bar,
 * next to the Circle and Triangle icons [found 2026-12-16 in the English EBOOT:
 * UTF-16 at file 0x603600 / 0x60360C, segment 0 at file 0x1000 -> 0x08804000]. */
static const uint16_t jp_lobby[]   = { 0x30ED, 0x30D3, 0x30FC, 0x3078, 0 };                 /* "to the lobby" */
static const uint16_t jp_counter[] = { 0x30AB, 0x30A6, 0x30F3, 0x30BF, 0x30FC, 0x3078, 0 }; /* "to the counter" */

static const text_fix k_fixes[] = {
    { 0x08E06600u, 12, jp_lobby,   "Lobby",   "server list, Circle: to the lobby" },
    { 0x08E0660Cu, 16, jp_counter, "Counter", "server list, Triangle: to the Matching Counter" },
};

void text_fix_apply(void) {
    for (size_t i = 0; i < sizeof k_fixes / sizeof k_fixes[0]; i++) {
        const text_fix *f = &k_fixes[i];
        uint32_t n = 0;
        int same = 1;
        for (; f->jp[n]; n++) if (psp_read16(f->addr + 2 * n) != f->jp[n]) { same = 0; break; }
        if (same && psp_read16(f->addr + 2 * n) != 0) same = 0;
        uint32_t len = 0;
        while (f->en[len]) len++;
        if (!same || 2 * (len + 1) > f->slot) {
            fprintf(stderr, "text fix: %s at 0x%08X not applied (%s)\n", f->what, f->addr,
                    same ? "English longer than the slot" : "the EBOOT holds other text there");
            continue;
        }
        uint32_t a = f->addr;
        for (uint32_t k = 0; k < len; k++, a += 2) psp_write16(a, (uint16_t)(unsigned char)f->en[k]);
        for (; a < f->addr + f->slot; a += 2) psp_write16(a, 0);
        fprintf(stderr, "text fix: %s at 0x%08X -> \"%s\"\n", f->what, f->addr, f->en);
        gamelog_note("text fix: %s -> \"%s\"", f->what, f->en);
    }
}
