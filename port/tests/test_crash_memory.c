/* What a crash report keeps of the game's memory (host/crash_memory.c), without the game: the
 * file and its size limit, and that no save key gets into anything it writes.
 *
 * MIT License (see LICENSE at the repository root). */
#include "psprecomp/cpu.h"
#include "psprecomp/mem.h"
#include "psprecomp/secrets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crash_memory.h"

static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

#define F     "test_crash_memory.bin"
#define F_OLD "test_crash_memory.old.bin"
#define T     "test_crash_memory.txt"
#define T_OLD "test_crash_memory.old.txt"

static const uint8_t GAME_KEY[16] = { 0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF,0x01 };
static const uint8_t FILE_KEY[16] = { 0xA0,0xB1,0xC2,0xD3,0xE4,0xF5,0x06,0x17,0x28,0x39,0x4A,0x5B,0x6C,0x7D,0x8E,0x9F };

static uint8_t *load(const char *path, long *n) {
    FILE *f = fopen(path, "rb");
    *n = -1;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f);
    uint8_t *b = (uint8_t *)malloc((size_t)*n + 1);
    if (b && fread(b, 1, (size_t)*n, f) != (size_t)*n) *n = -1;
    fclose(f);
    return b;
}
static int count(const uint8_t *b, long n, const uint8_t k[16]) {
    int c = 0;
    for (long i = 0; i + 16 <= n; i++) if (b[i] == k[0] && !memcmp(b + i, k, 16)) c++;
    return c;
}
static uint32_t rd(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static void put(uint32_t addr, const uint8_t k[16]) { memcpy(psp_mem_ptr(addr, 16), k, 16); }

int main(void) {
    const char *why = NULL;
    long n;
    uint8_t *b, swapped[16];
    remove(F); remove(F_OLD); remove(T); remove(T_OLD);
    if (psp_mem_init() != 0) return 1;
    for (int i = 0; i < 16; i++) swapped[i] = GAME_KEY[i ^ 3];

    /* before the game's key is known: nothing at all, also with the key file's keys known */
    psp_secret_add(FILE_KEY, 0);
    psp_cpu.r[4] = 0x08900000u;
    CHECK(crash_memory_save(F, &why) != 0 && why && why[0], "saved without knowing the game's key");
    b = load(F, &n); CHECK(!b, "a file was left"); free(b);
    FILE *t = fopen(T, "w"); crash_memory_text(t); fclose(t);
    b = load(T, &n); CHECK(n == 0, "text without knowing the game's key (%ld bytes)", n); free(b);

    /* a key of zeros is no key */
    static const uint8_t ZERO[16];
    psp_secret_add(ZERO, 1);
    CHECK(!psp_secret_game_known(), "zeros taken for the game's key");
    psp_secret_add(GAME_KEY, 1);

    const uint32_t at[] = { 0x08900010u, 0x08910003u, 0x0890FFF9u /* across two pieces of 64 KB */,
                            0x09FFFFF0u /* the end */, 0x08000000u, 0x04001235u, 0x00010101u };
    for (int i = 0; i < 7; i++) put(at[i], i & 1 ? FILE_KEY : GAME_KEY);
    put(0x08A00001u, swapped);
    psp_write32(0x08900000u, 0x12345678u);
    psp_write32(0x08900030u, 0xCAFEF00Du);
    psp_write32(0x041FFFFCu, 0x0BADBEEFu);
    psp_write32(0x00013FFCu, 0x600DF00Du);
    memcpy(&psp_cpu.r[8], GAME_KEY, 16);          /* t0-t3 */
    psp_cpu.r[17] = 0x09058ACCu; psp_cpu.r[29] = 0x09FFFFC0u; psp_cpu.f[20] = 1.0f;

    CHECK(crash_memory_save(F, &why) == 0, "not saved: %s", why);
    b = load(F, &n);
    CHECK(n == CRASH_MEMORY_SIZE, "size %ld, not %ld", n, CRASH_MEMORY_SIZE);
    if (b && n == CRASH_MEMORY_SIZE) {
        CHECK(!count(b, n, GAME_KEY), "the game's key is in the file");
        CHECK(!count(b, n, FILE_KEY), "a key of psp_keys.txt is in the file");
        CHECK(!count(b, n, swapped), "the game's key, words reversed, is in the file");
        CHECK(!memcmp(b, CRASH_MEMORY_MAGIC, 8) && rd(b + 12) == 3, "header");
        CHECK(rd(b + 256 + 17 * 4) == 0x09058ACCu, "s1 0x%08X", rd(b + 256 + 17 * 4));
        CHECK(rd(b + 256 + (35 + 20) * 4) == 0x3F800000u, "f20");
        const uint8_t *ram = b + rd(b + 24), *vram = b + rd(b + 36), *scr = b + rd(b + 48);
        CHECK(rd(b + 16) == 0x08000000u && rd(b + 28) == 0x04000000u && rd(b + 40) == 0x00010000u, "ranges");
        CHECK(rd(ram + 0x900000) == 0x12345678u && rd(ram + 0x900030) == 0xCAFEF00Du, "RAM");
        CHECK(rd(vram + 0x1FFFFC) == 0x0BADBEEFu, "VRAM");
        CHECK(rd(scr + 0x3FFC) == 0x600DF00Du, "scratchpad");
        /* only the keys are missing: put them back into the copy and it is the game's memory */
        uint8_t *r = (uint8_t *)malloc(0x02000000);
        memcpy(r, ram, 0x02000000);
        for (int i = 0; i < 5; i++) memcpy(r + (at[i] - 0x08000000u), i & 1 ? FILE_KEY : GAME_KEY, 16);
        memcpy(r + 0xA00001, swapped, 16);
        CHECK(!memcmp(r, psp_mem.ram, 0x02000000), "RAM differs outside the keys");
        free(r);
    }
    free(b);
    CHECK(count(psp_mem.ram, 0x02000000, GAME_KEY) > 0, "the game's own memory was changed");

    /* the text */
    t = fopen(T, "w"); crash_memory_text(t); fclose(t);
    b = load(T, &n);
    if (b && n > 0) {
        b[n] = 0;
        CHECK(strstr((char *)b, "08900000>") && strstr((char *)b, "12345678"), "a0's memory");
        CHECK(strstr((char *)b, "s1 0x09058ACC"), "s1");
        CHECK(!strstr((char *)b, "44332211") && !strstr((char *)b, "88776655"), "the key is in the text");
        CHECK(n < 40000, "text of %ld bytes", n);
    } else CHECK(0, "no text");
    free(b);

    /* never more than two files; the newest and the one before */
    psp_write32(0x08900000u, 2); CHECK(crash_memory_save(F, &why) == 0, "2nd: %s", why);
    psp_write32(0x08900000u, 3); CHECK(crash_memory_save(F, &why) == 0, "3rd: %s", why);
    b = load(F, &n);     CHECK(b && rd(b + CRASH_MEMORY_DATA + 0x900000) == 3, "newest"); free(b);
    b = load(F_OLD, &n); CHECK(b && n == CRASH_MEMORY_SIZE && rd(b + CRASH_MEMORY_DATA + 0x900000) == 2, "the one before"); free(b);

    /* a finished file: a key inside a piece, one across two pieces, one at the end */
    t = fopen(T, "wb");
    for (int i = 0; i < 200000; i++) fputc('x', t);
    fseek(t, 1000, SEEK_SET);   fwrite(GAME_KEY, 1, 16, t);
    fseek(t, 65530, SEEK_SET);  fwrite(FILE_KEY, 1, 16, t);
    fseek(t, 199984, SEEK_SET); fwrite(GAME_KEY, 1, 16, t);
    fclose(t);
    CHECK(crash_memory_clean_file(T) == 3, "keys cleaned");
    b = load(T, &n);
    CHECK(n == 200000 && !count(b, n, GAME_KEY) && !count(b, n, FILE_KEY) && b[999] == 'x' && b[1016] == 'x', "cleaned file");
    free(b);
    CHECK(crash_memory_clean_file("no/such/file") == -1, "a missing file");

    /* the log's limit */
    crash_memory_rotate(T, 200000);
    b = load(T, &n); CHECK(n == 200000, "moved at the limit"); free(b);
    crash_memory_rotate(T, 199999);
    b = load(T, &n); CHECK(!b, "not moved over the limit"); free(b);
    b = load(T_OLD, &n); CHECK(n == 200000, "moved file"); free(b);

    remove(F); remove(F_OLD); remove(T); remove(T_OLD);
    psp_mem_free();
    printf("crash memory: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
