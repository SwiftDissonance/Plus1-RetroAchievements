/* test_boss_fade.c: the script change of host/boss_fade.c on made-up script cells, run by a small
 * interpreter of the few codes they use. Ours, MIT. */
#include "boss_fade.h"

#include <stdio.h>
#include <string.h>

/* boss_fade.c's hook is not used here */
#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>

#define BASE 0x09000000u
static uint32_t m[256];
static int n, writes, checks, failures;

static uint32_t rd(uint32_t a) { const uint32_t i = (a - BASE) / 4; return i < 256 ? m[i] : 0; }
static void wr(uint32_t a, uint32_t v) { m[(a - BASE) / 4] = v; writes++; }
static void put(uint32_t v) { m[n++] = v; }

static void expect(const char *what, int got, int want) {
    checks++;
    if (got != want) { failures++; printf("FAIL %s: got %d, want %d\n", what, got, want); }
}

/* FLAG 0 == if [FLAG if-not-wait] start NAME then ; as the quest's script has it. The start's cell. */
static int look, start;
static void script(const char *name, uint32_t word_op, uint32_t compare) {
    memset(m, 0, sizeof m);
    n = 0;
    writes = 0;
    put(27);
    put(2); put(65);                      /* other code before it */
    put(word_op); put(0x096BCAF4u);       /* the flag's word */
    put(2); put(0); look = n; put(compare); put(45);
    const int jump = n; put(0);
    const int wait = n;
    put(word_op); put(0x096BCAF4u); put(45); put(3);      /* not over yet: go on to the yield */
    put(44); put(4);                                      /* over: past it */
    put(85); put(44); put((uint32_t)(wait - n));          /* yield, look again */
    start = n;
    put(70); put(7);
    char text[28] = { 0 };
    strncpy(text, name, sizeof text - 1);
    for (int k = 0; k < 7; k++) put((uint8_t)text[4 * k] | (uint32_t)(uint8_t)text[4 * k + 1] << 8 | (uint32_t)(uint8_t)text[4 * k + 2] << 16 | (uint32_t)(uint8_t)text[4 * k + 3] << 24);
    put(77); put(0x08EBA3C8u);
    put(27);
    m[jump] = (uint32_t)(n - jump);
    put(0);
}

/* Runs it with the scene over after `over` yields. The yields until the fade starts, or -1: never. */
static int run(int over) {
    int st[8], sp = 0, yields = 0, started = -1;
    for (int i = 0, steps = 0; steps < 1000 && i < n; steps++) {
        switch (m[i]) {
        case 0: return started;
        case 2: st[sp++] = (int)m[i + 1]; i += 2; break;
        case 18: sp--; st[sp - 1] = st[sp - 1] == st[sp]; i++; break;
        case 20: sp--; st[sp - 1] = st[sp - 1] >= st[sp]; i++; break;
        case 27: if (sp) sp--; i++; break;
        case 44: i += 1 + (int)m[i + 1]; break;
        case 45: i = st[--sp] ? i + 2 : i + 1 + (int)m[i + 1]; break;
        case 70: i += 2 + (int)m[i + 1]; break;
        case 76: st[sp++] = yields >= over; i += 2; break;
        case 77: started = yields; st[sp++] = 0; i += 2; break;
        case 85: yields++; i++; break;
        default: return -2;
        }
        if (sp < 0 || sp > 6) return -3;
    }
    return -4;
}

int main(void) {
    const char *fade = "cwFade_Boss_Rtm_To_Result";
    script(fade, 76, 18);
    expect("as shipped, the scene ends 9 frames later: the fade starts then", run(9), 9);
    expect("as shipped, the scene ended first: no fade back in (the black results screen)", run(0), -1);
    expect("the look is found", (int)(boss_fade_patch(BASE, rd, wr) - BASE) / 4, look);
    expect("one cell is written", writes, 1);
    expect("changed, the scene ends 9 frames later: the same", run(9), 9);
    expect("changed, the scene ends 1 frame later: the same", run(1), 1);
    expect("changed, the scene ended first: the fade starts at once", run(0), 0);
    expect("a second time there is nothing to do", (int)boss_fade_patch(BASE, rd, wr), 0);
    expect("and nothing is written", writes, 1);

    script(fade, 77, 18);
    expect("found with the flag's word as a native too", (int)(boss_fade_patch(BASE, rd, wr) - BASE) / 4, look);
    script("cwFade_Boss_Rtm_To_Lobby", 76, 18);
    expect("another thread's name: left alone", (int)boss_fade_patch(BASE, rd, wr), 0);
    script(fade, 76, 19);
    expect("another comparison: left alone", (int)boss_fade_patch(BASE, rd, wr), 0);
    script(fade, 76, 18);
    expect("behind the place the script is at: left alone", (int)boss_fade_patch(BASE + 4 * (uint32_t)start, rd, wr), 0);
    memset(m, 0, sizeof m);
    expect("empty memory: left alone", (int)boss_fade_patch(BASE, rd, wr), 0);
    expect("nothing written in those", writes, 0);

    printf("test_boss_fade: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
