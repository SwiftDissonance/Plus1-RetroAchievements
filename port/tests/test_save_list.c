/* The draw list while the game saves (host/savelist.c, STATUS 6aa), without the game: the hooks
 * run around stand-ins for the game's list start and finish, a list longer than the game's room
 * is written the way the game writes it, and the real GE runs it.
 *  1. With the fix: the list goes to its own memory, the parked UI textures stay as they were,
 *     and the list's last command (past the old room) is drawn.
 *  2. The same with the list left in the game's own room: the textures are overwritten.
 *  3. The game's guard (start again in the "current buffer") gets the same memory and room;
 *     other lists are left alone.
 *  4. Normal play's two lists, as the game's table names them, get our memory and the table with it, also
 *     after the game has made the table anew.
 *
 * MIT License (see LICENSE at the repository root). */
#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/hle.h"
#include "psprecomp/mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "savelist.h"

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

#define P_LIST_BASE 0x08EDA738u
#define P_STATE     0x08ED9394u
#define P_PLAY_LISTS 0x08EDA748u
#define P_CTX       0x08FA2AB8u
#define CTX         0x08FA2ABCu
#define VRAM_LIST   0x040CC000u
#define UI          0x04100000u
#define UI_SIZE     0x000DC000u
#define FB          0x04000000u
#define VERTS       0x08810000u

static uint32_t g_kind, g_buf, g_size;
static void game_list_start(void) {
    g_kind = psp_cpu.r[PSP_REG_A0]; g_buf = psp_cpu.r[PSP_REG_A1]; g_size = psp_cpu.r[PSP_REG_A2];
    psp_write32(P_CTX, CTX);
    psp_write32(CTX + 4, g_buf & 0x1FFFFFFFu);
    psp_write32(CTX + 8, g_buf & 0x1FFFFFFFu);
}
static void game_list_finish(void) { psp_cpu.r[PSP_REG_V0] = psp_read32(CTX + 8) - psp_read32(CTX + 4); }

static void list_start(uint32_t buf, uint32_t size) {
    psp_cpu.r[PSP_REG_A0] = 0; psp_cpu.r[PSP_REG_A1] = buf; psp_cpu.r[PSP_REG_A2] = size;
    psp_hook_find(0x08DABF4Cu)(game_list_start);
}
static void cmd(uint8_t op, uint32_t arg) {
    const uint32_t at = psp_read32(CTX + 8);
    psp_write32(at, ((uint32_t)op << 24) | (arg & 0xFFFFFF));
    psp_write32(CTX + 8, at + 4);
}

static uint8_t g_ui[UI_SIZE];

/* One saving frame with a list of about `bytes`: returns how many bytes of the UI block changed. */
static uint32_t saving_frame(uint32_t bytes) {
    uint8_t *ui = (uint8_t *)psp_mem_ptr(UI, UI_SIZE);
    for (uint32_t i = 0; i < UI_SIZE; i++) ui[i] = (uint8_t)(i * 7u + (i >> 8) + 1u);
    memcpy(g_ui, ui, UI_SIZE);
    psp_write32(FB + (20 * 512 + 20) * 4, 0);
    psp_write32(P_STATE, 2);
    psp_write32(P_LIST_BASE, VRAM_LIST);       /* as 0x08B862B0 does, then starts the list there */
    list_start(VRAM_LIST, 0x34000);

    cmd(0x10, (VERTS >> 8) & 0xFF0000);
    cmd(0x9C, FB & 0xFFFFFF); cmd(0x9D, ((FB >> 8) & 0xFF0000) | 512); cmd(0xD2, 3);
    cmd(0xD4, 0); cmd(0xD5, (271u << 10) | 479u);
    cmd(0x12, (7u << 2) | (2u << 7) | (1u << 23));     /* 8888 colour, 16-bit position, through */
    while (psp_read32(CTX + 8) - psp_read32(CTX + 4) < bytes) cmd(0xE7, 0);   /* depth mask, over and over */
    for (int i = 0; i < 2; i++) {                       /* a white sprite, the list's last draw */
        const uint32_t a = VERTS + (uint32_t)i * 12;
        psp_write32(a, 0xFFFFFFFFu);
        psp_write16(a + 4, (uint16_t)(10 + i * 40)); psp_write16(a + 6, (uint16_t)(10 + i * 40)); psp_write16(a + 8, 0);
    }
    cmd(0x01, VERTS & 0xFFFFFF);
    cmd(0x04, (6u << 16) | 2);
    cmd(0x0F, 0); cmd(0x0C, 0);
    psp_hook_find(0x08DAC954u)(game_list_finish);

    psp_cpu.r[PSP_REG_A0] = psp_read32(CTX + 4); psp_cpu.r[PSP_REG_A1] = 0;
    psp_cpu.r[PSP_REG_A2] = 0; psp_cpu.r[PSP_REG_A3] = 0;
    psp_hle_call(0xAB49E76A);                           /* sceGeListEnQueue: runs it */

    uint32_t n = 0;
    for (uint32_t i = 0; i < UI_SIZE; i++) n += ui[i] != g_ui[i];
    return n;
}

int main(void) {
    static const uint32_t LEN[] = { 0x8000, 0x33F00, 0x38D50, 0x50000, 0x76000, 0x1F0000 };
    if (psp_mem_init() != 0) { printf("no memory\n"); return 1; }
    psp_cpu_reset();
    psp_hle_init();
    savelist_init();

    for (unsigned i = 0; i < sizeof LEN / sizeof LEN[0]; i++) {
        const uint32_t n = saving_frame(LEN[i]);
        CHECK(n == 0, "list 0x%X: %u bytes of the UI textures changed", LEN[i], n);
        CHECK((g_buf & 0x1FFFFFFFu) >= PSP_HOST_RAM_BASE && g_buf + SAVELIST_SIZE <= PSP_GE_RAM_TOP, "list at 0x%08X", g_buf);
        CHECK(g_size == SAVELIST_SIZE && g_kind == 0, "size 0x%X kind %u", g_size, g_kind);
        CHECK(psp_read32(P_LIST_BASE) == g_buf, "current buffer 0x%08X, list 0x%08X", psp_read32(P_LIST_BASE), g_buf);
        CHECK((psp_read32(FB + (20 * 512 + 20) * 4) & 0xFFFFFF) == 0xFFFFFF, "list 0x%X: its last draw is missing", LEN[i]);
    }
    const uint32_t ours = g_buf;
    list_start(psp_read32(P_LIST_BASE), 0x34000);       /* the guard, 0x08B85A38 */
    CHECK(g_buf == ours && g_size == SAVELIST_SIZE, "guard: 0x%08X, 0x%X", g_buf, g_size);
    psp_write32(P_LIST_BASE, 0x08638000);               /* normal play again */
    list_start(0x08638000, 0x76000);
    CHECK(g_buf == 0x08638000 && g_size == 0x76000 && psp_read32(P_LIST_BASE) == 0x08638000, "normal play: 0x%08X, 0x%X", g_buf, g_size);
    list_start(0x08A00000, 0x1000);
    CHECK(g_buf == 0x08A00000 && g_size == 0x1000 && psp_read32(P_LIST_BASE) == 0x08638000, "another list: 0x%08X, 0x%X", g_buf, g_size);

    uint32_t play[2] = { 0, 0 };
    static const uint32_t GAME_PLAY[2] = { 0x08638000u, 0x086AE000u };
    for (int round = 0; round < 2; round++) {             /* the second one: a save has come between */
        for (uint32_t i = 0; i < 2; i++) psp_write32(P_PLAY_LISTS + 4 * i, GAME_PLAY[i]);
        for (uint32_t frame = 0; frame < 4; frame++) {
            const uint32_t i = frame & 1, buf = psp_read32(P_PLAY_LISTS + 4 * i);
            psp_write32(P_LIST_BASE, buf);
            list_start(buf, 0x76000);
            CHECK(g_buf >= PSP_HOST_RAM_BASE && g_buf + PLAYLIST_SIZE <= PSP_GE_RAM_TOP, "play list %u at 0x%08X", i, g_buf);
            CHECK(psp_read32(P_PLAY_LISTS + 4 * i) == g_buf && psp_read32(P_LIST_BASE) == g_buf && g_size == PLAYLIST_SIZE, "play list %u: the table, the buffer or the size 0x%X", i, g_size);
            CHECK(!play[i] || play[i] == g_buf, "play list %u moved", i);
            play[i] = g_buf;
        }
    }
    const uint32_t gap = play[0] < play[1] ? play[1] - play[0] : play[0] - play[1];
    CHECK(gap >= PLAYLIST_SIZE && play[0] != ours && play[1] != ours, "the lists overlap: 0x%08X, 0x%08X", play[0], play[1]);
    psp_write32(P_PLAY_LISTS, 0); psp_write32(P_PLAY_LISTS + 4, 0);

    savelist_test(1, 0);                                /* without the fix (the longest one would run past video memory) */
    for (unsigned i = 0; i < sizeof LEN / sizeof LEN[0] - 1; i++) {
        const uint32_t n = saving_frame(LEN[i]);
        CHECK(g_buf == VRAM_LIST, "game's room: list at 0x%08X", g_buf);
        CHECK((n != 0) == (LEN[i] >= 0x34000), "game's room, list 0x%X: %u bytes changed", LEN[i], n);
        printf("  without the fix, a list of 0x%06X bytes changes %u bytes of the UI textures\n", LEN[i], n);
    }
    printf("test_save_list: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
