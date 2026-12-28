/* The game's draw list while it saves (STATUS 6aa: menu icons and the loading screen turned to noise).
 *
 * The game builds one GE list per frame. In normal play it uses two buffers of 0x76000 bytes in
 * the PSP's volatile memory. A save needs that memory, so the game frees it and, until the save is
 * over (buffer state 0x08ED9394 = 2):
 *   - builds its list in video memory at 0x040CC000, right after the three 16-bit frame buffers,
 *     where there are 0x34000 bytes;
 *   - parks 0xDC000 bytes of UI textures (menu icons, the loading picture) right after it, at
 *     0x04100000, and copies them back when the save is over.
 * Nothing stops a list longer than 0x34000 bytes: the game's own guard (0x08B85A38: past 0x24000
 * bytes, draw what there is and start again) is called from five places only. A longer list
 * overwrites the parked textures, and the copy back makes that last until the game restarts.
 *
 * Here the save-time list gets a block of its own in the memory the port has beyond the PSP's
 * (extram.c; below 0x10000000, so the GE's 28-bit addresses reach it). Every list starts in
 * 0x08DABF4C (a0 = kind, a1 = buffer, a2 = its size); a start at 0x040CC000 is given our block, and the game's
 * "current list buffer" word is set to it, so the guard starts again there too. Nothing of this
 * is in a save.
 *
 * The two buffers of normal play get blocks of their own as well: with more technics in play than the
 * PSP has room for (effect_limit.c) a list was 0x7735C bytes long, and what follows the second buffer
 * is the UI textures again (the loading picture was damaged). The game keeps both addresses in
 * a table and always starts, runs and writes back a list by it, so the table gets ours. The game makes
 * the table anew after a save; the next list start puts ours back.
 *
 * MIT License (see LICENSE at the repository root). */
#include "savelist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "extram.h"
#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/mem.h"

#define FN_LIST_START  0x08DABF4Cu   /* (kind, buffer, size) */
#define FN_LIST_FINISH 0x08DAC954u   /* returns the list's length in bytes */
#define P_LIST_BASE    0x08EDA738u   /* the current list buffer */
#define P_PLAY_LISTS   0x08EDA748u   /* the two buffers of normal play; 0 while they are gone */
#define P_STATE        0x08ED9394u   /* where the buffers are: 2 = in video memory (saving) */
#define P_CTX          0x08FA2AB8u   /* -> the open list: +4 its start, +8 where the next command goes */
#define GAME_SAVE_LIST 0x040CC000u
#define GAME_SAVE_ROOM 0x00034000u
#define GAME_PLAY_ROOM 0x00076000u

static uint32_t g_room;            /* our block, 0 = not made yet */
static int      g_no_room;
static uint32_t g_play[2];         /* our blocks for normal play */
static int      g_no_play;
static int      g_game_room;       /* test: leave the list where the game puts it */

static uint32_t g_longest[2][2];   /* [saving][draw distance far] */
static uint32_t g_save_longest, g_save_lists;
static int      g_saving;

/* A start in one of normal play's buffers goes to our block for it, and the table with it. */
static void play_room(void) {
    const uint32_t buf = psp_cpu.r[PSP_REG_A1];
    if (!buf) return;
    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t at = P_PLAY_LISTS + 4 * i;
        if (psp_read32(at) != buf) continue;
        if (buf != g_play[i]) {
            if (!g_play[i] && !g_no_play) {
                g_play[i] = extram_alloc(PLAYLIST_SIZE);
                if (g_play[i]) fprintf(stderr, "graphics: draw list %u has its own memory (0x%08X, %u KB)\n", i, g_play[i], PLAYLIST_SIZE / 1024u);
                else { g_no_play = 1; fprintf(stderr, "graphics: no memory for draw list %u: it stays in the game's\n", i); }
            }
            if (!g_play[i]) return;
            psp_write32(at, g_play[i]);
            if (psp_read32(P_LIST_BASE) == buf) psp_write32(P_LIST_BASE, g_play[i]);
            psp_cpu.r[PSP_REG_A1] = g_play[i];
        }
        psp_cpu.r[PSP_REG_A2] = PLAYLIST_SIZE;
        return;
    }
}

static void hook_list_start(void (*original)(void)) {
    play_room();
    const uint32_t buf = psp_cpu.r[PSP_REG_A1];
    if ((buf & 0x1FFFFFFFu) == GAME_SAVE_LIST && !g_game_room) {
        if (!g_room && !g_no_room) {
            g_room = extram_alloc(SAVELIST_SIZE);
            g_no_room = !g_room;
            if (g_room) fprintf(stderr, "graphics: the draw list while saving has its own memory (0x%08X, %u KB)\n", g_room, SAVELIST_SIZE / 1024u);
            else        fprintf(stderr, "graphics: no memory for the draw list while saving: it stays in video memory\n");
        }
        if (g_room) {
            if (psp_read32(P_LIST_BASE) == buf) psp_write32(P_LIST_BASE, g_room);
            psp_cpu.r[PSP_REG_A1] = g_room;
        }
    }
    if (g_room && psp_cpu.r[PSP_REG_A1] == g_room) psp_cpu.r[PSP_REG_A2] = SAVELIST_SIZE;
    original();
}

static void hook_list_finish(void (*original)(void)) {
    const uint32_t ctx = psp_read32(P_CTX);
    const int frame = ctx && !((psp_read32(ctx + 4) ^ psp_read32(P_LIST_BASE)) & 0x1FFFFFFFu);   /* the start has the uncached bit */
    original();
    if (!frame) return;            /* another list (a movie, a dialog) */
    const uint32_t len = psp_cpu.r[PSP_REG_V0];
    const int saving = psp_read32(P_STATE) == 2, is_far = psp_switch[0] != 0;
    if (len > g_longest[saving][is_far]) {
        g_longest[saving][is_far] = len;
        const uint32_t base = psp_read32(P_LIST_BASE), room = base && (base == g_play[0] || base == g_play[1]) ? PLAYLIST_SIZE : GAME_PLAY_ROOM;
        if (!saving && len > room)
            fprintf(stderr, "graphics: WARNING: a draw list of 0x%X bytes is longer than its buffer (0x%X)\n", len, room);
    }
    if (saving) {
        g_saving = 1;
        g_save_lists++;
        if (len > g_save_longest) g_save_longest = len;
    } else if (g_saving) {
        fprintf(stderr, "graphics: while saving: %u draw lists, the longest 0x%X bytes%s\n", g_save_lists, g_save_longest,
                g_save_longest > GAME_SAVE_ROOM ? " (more than the 0x34000 the game has for it)" : "");
        g_saving = 0;
        g_save_longest = g_save_lists = 0;
    }
}

void savelist_report(void) {
    fprintf(stderr, "graphics: longest draw lists: playing 0x%X (draw distance normal), 0x%X (far) of 0x%X (the game's own room: 0x%X); saving 0x%X (normal), 0x%X (far)\n",
            g_longest[0][0], g_longest[0][1], g_play[0] ? PLAYLIST_SIZE : GAME_PLAY_ROOM, GAME_PLAY_ROOM, g_longest[1][0], g_longest[1][1]);
}

#ifndef PSP2I_PROD
/* Test runs: PSP2I_TEST_SAVE_LIST_CHECK=1 compares the parked UI textures with a copy of
 * them made at the end of the last frame before the save, at the end of every saving frame and
 * once more after they were copied back.
 * PSP2I_TEST_SAVE_LIST_PAD=<bytes> puts that many bytes of empty GE commands into every
 * saving frame's list; PSP2I_TEST_SAVE_LIST_GAME_ROOM=1 leaves the list in the game's own room. */
#define FN_FRAME_START 0x08B86170u
#define FN_FRAME_END   0x08B86320u
#define P_FRAME_OPEN   0x08EDA73Cu   /* byte: between the two */
#define P_UI_PARKED    0x08EE2114u   /* -> the UI textures while saving */
#define P_UI_HOME      0x08EE2118u   /* -> and in normal play */
#define UI_SIZE        0x000DC000u
static uint32_t g_pad;
static int      g_check;
static uint8_t *g_ui;
static int      g_ui_have, g_ui_saving;
static unsigned g_ui_frames, g_ui_bad;

void savelist_test(int game_room, uint32_t pad) { g_game_room = game_room; g_pad = pad; }

static uint32_t ui_differ(uint32_t at, uint32_t *first) {
    const uint8_t *p = (const uint8_t *)psp_mem_ptr(at, UI_SIZE);
    uint32_t n = 0;
    *first = 0;
    for (uint32_t i = 0; p && i < UI_SIZE; i++)
        if (p[i] != g_ui[i] && !n++) *first = i;
    return p ? n : UI_SIZE;
}

static void hook_frame_start(void (*original)(void)) {
    const int opens = !psp_read8(P_FRAME_OPEN), saving = psp_read32(P_STATE) == 2;
    uint32_t first;
    original();
    if (!opens) return;
    if (!saving) {
        if (g_ui_saving) {
            const uint32_t home = psp_read32(P_UI_HOME), n = ui_differ(home, &first);
            fprintf(stderr, "save-list check: %s: after the save the UI textures at 0x%08X have %u changed bytes (first +0x%X); %u of %u saving frames changed them\n",
                    n || g_ui_bad ? "CHANGED" : "ok", home, n, first, g_ui_bad, g_ui_frames);
            g_ui_saving = 0;
        }
        return;
    }
    if (!g_ui_have) return;
    if (!g_ui_saving) {
        g_ui_saving = 1;
        g_ui_frames = g_ui_bad = 0;
        fprintf(stderr, "save-list check: the save starts: list at 0x%08X, UI textures at 0x%08X (%u bytes unlike the copy), %u bytes added to each list\n",
                psp_read32(P_LIST_BASE), psp_read32(P_UI_PARKED), ui_differ(psp_read32(P_UI_PARKED), &first), g_pad);
    }
    if (g_pad) {
        const uint32_t ctx = psp_read32(P_CTX), at = psp_read32(ctx + 8);
        void *p = psp_mem_ptr(at, g_pad);
        if (p) { memset(p, 0, g_pad); psp_write32(ctx + 8, at + g_pad); }   /* 0 = the GE's no-operation */
    }
}

static void hook_frame_end(void (*original)(void)) {
    const int open = psp_read8(P_FRAME_OPEN), saving = psp_read32(P_STATE) == 2;
    if (open && !saving) {
        if (!g_ui) g_ui = (uint8_t *)malloc(UI_SIZE);
        g_ui_have = g_ui && psp_mem_read_block(g_ui, psp_read32(P_UI_HOME), UI_SIZE) == 0;
    }
    if (open && saving && g_ui_saving) {
        uint32_t first;
        const uint32_t n = ui_differ(psp_read32(P_UI_PARKED), &first);
        g_ui_frames++;
        if (n && !g_ui_bad++) fprintf(stderr, "save-list check: saving frame %u: %u bytes of the parked UI textures changed, first +0x%X\n", g_ui_frames, n, first);
    }
    original();
}
#endif

void savelist_init(void) {
    psp_hook_set(FN_LIST_START, hook_list_start);
    psp_hook_set(FN_LIST_FINISH, hook_list_finish);
#ifndef PSP2I_PROD
    const char *e = getenv("PSP2I_TEST_SAVE_LIST_PAD");
    if (e) g_pad = (uint32_t)strtoul(e, NULL, 0) & ~3u;
    e = getenv("PSP2I_TEST_SAVE_LIST_GAME_ROOM");
    if (e) g_game_room = atoi(e);
    e = getenv("PSP2I_TEST_SAVE_LIST_CHECK");
    g_check = (e && atoi(e)) || g_pad || g_game_room;
    if (g_check) {
        psp_hook_set(FN_FRAME_START, hook_frame_start);
        psp_hook_set(FN_FRAME_END, hook_frame_end);
    }
#endif
}
