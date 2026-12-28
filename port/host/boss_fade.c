/* The black results screen after a boss whose death plays as a scene (2026-12-23). MIT License. Ours.
 *
 * Two parts of the quest's own script meet there, each on its own thread:
 *  - when the scene is over, "boss death end" turns the screen black at once;
 *  - "mission success" waits 8 s, starts the results, and looks whether the scene is over. Not yet:
 *    it waits for it, then starts cwFade_Boss_Rtm_To_Result (black, 1 s, fade back in).
 *    Already: it does nothing, and nobody fades the picture back in. The results stay black.
 * The scene only has to end a moment too early: 16 to 18 vblanks in the run traced, at 60 fps.
 *
 * The look is "scene over == 0" and a jump past all of it when that is false. Here "==" becomes ">=",
 * which is always true for the 0 or 1 it gets: with the scene over, the script's own wait ends at once
 * and its own fade runs. When the scene ends later, the script does exactly what it did. */
#include "boss_fade.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <stddef.h>
#include <string.h>

#define FN_THREAD_CREATE 0x08D3E718u   /* the script's thread.create; the results thread starts right before the look */
#define VM_IP            16u           /* its caller, the script interpreter, keeps the next cell here on its stack */

enum { OP_NUMBER = 2, OP_EQUAL = 18, OP_NOT_LESS = 20, OP_JUMP_IF_NOT = 45, OP_TEXT = 70, OP_WORD = 76, OP_NATIVE = 77 };

#define LOOK_CELLS 64u   /* the look is 30 cells on */
#define SKIP_CELLS 96u   /* and jumps over 47 */

static void (*g_log)(const char *fmt, ...);

static int names_the_fade(uint32_t text, uint32_t (*read)(uint32_t)) {
    static const char NAME[28] = "cwFade_Boss_Rtm_To_Result";
    for (uint32_t k = 0; k < 7; k++) {
        const uint32_t w = read(text + 4 * k);
        const char c[4] = { (char)w, (char)(w >> 8), (char)(w >> 16), (char)(w >> 24) };
        if (memcmp(c, NAME + 4 * k, 4)) return 0;
    }
    return 1;
}

uint32_t boss_fade_patch(uint32_t ip, uint32_t (*read)(uint32_t), void (*write)(uint32_t, uint32_t)) {
    for (uint32_t k = 0; k < LOOK_CELLS; k++) {
        const uint32_t a = ip + 4 * k;   /* word NAME, 0, ==, jump if not */
        const uint32_t op = read(a);
        if ((op != OP_WORD && op != OP_NATIVE) || read(a + 8) != OP_NUMBER || read(a + 12) != 0
            || read(a + 16) != OP_EQUAL || read(a + 20) != OP_JUMP_IF_NOT) continue;
        const uint32_t skip = read(a + 24);   /* counted from its own cell */
        if (skip < 8 || skip > SKIP_CELLS) continue;
        for (uint32_t j = 1; j + 9 <= skip; j++) {
            const uint32_t t = a + 24 + 4 * j;
            if (read(t) == OP_TEXT && read(t + 4) == 7 && names_the_fade(t + 8, read)) {
                write(a + 16, OP_NOT_LESS);
                return a + 16;
            }
        }
    }
    return 0;
}

static void hook_thread_create(void (*original)(void)) {
    const uint32_t sp = psp_cpu.r[PSP_REG_SP];
    const uint32_t ip = sp >= 0x08800000u && sp < 0x09FFFFC0u && !(sp & 3) ? psp_read32(sp + VM_IP) : 0;
    if (ip >= 0x08800000u && ip < 0x0A000000u - 4 * (LOOK_CELLS + SKIP_CELLS + 16) && !(ip & 3)) {
        const uint32_t at = boss_fade_patch(ip, psp_read32, psp_write32);
        if (at && g_log) g_log("[quest] boss scene: the results fade back in also when the scene ends first (script cell 0x%08X)", at);
    }
    original();
}

void boss_fade_init(void (*log)(const char *fmt, ...)) {
    g_log = log;
    psp_hook_set(FN_THREAD_CREATE, hook_thread_create);
}
