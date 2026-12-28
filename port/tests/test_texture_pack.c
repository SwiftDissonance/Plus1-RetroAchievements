/* host/texture_pack.c without a renderer: the textures.ini parser, PPSSPP's key wildcards, missing
 * files, and the key of a texture from its bytes. With PSP2I_TEST_TEXTURE_PACK=<a pack folder>
 * also that pack's textures.ini. */

#include "texture_pack.h"
#define XXH_INLINE_ALL
#include "../third_party/xxhash/xxhash.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#  include <direct.h>
#  include <process.h>
#  define mkdir1(p) _mkdir(p)
#  define getpid _getpid
#else
#  include <sys/stat.h>
#  include <unistd.h>
#  define mkdir1(p) mkdir(p, 0777)
#endif

void gamelog_note(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static int failures, checks;
#define CHECK(cond, ...)                                       \
    do {                                                       \
        checks++;                                              \
        if (!(cond)) {                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);        \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
            failures++;                                        \
        }                                                      \
    } while (0)

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

static tpack_key K(uint32_t a, uint32_t c, uint32_t d) { tpack_key k = { a, c, d }; return k; }

static const char *name_of(int id) {
    const char *p = tpack_image_path(id);
    if (!p) return "(none)";
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void test_synthetic(const char *root) {
    char dir[400], p[600];
    snprintf(dir, sizeof dir, "%s/pack", root);
    mkdir1(root);
    mkdir1(dir);
    snprintf(p, sizeof p, "%s/sub", dir);
    mkdir1(p);
    snprintf(p, sizeof p, "%s/textures.ini", dir);
    put(p, "\xEF\xBB\xBF"
           "# a pack\r\n"
           "[options]\r\n"
           "version = 1\r\n"
           "hash = xxh64\r\n"
           "ignoreAddress = \"true\"\r\n"
           "\r\n"
           "[hashes]\r\n"
           "00000000aaaaaaaabbbbbbbb = exact.png\r\n"
           "00000000AAAAAAAAcccccccc = sub/Upper.png\r\n"
           "0000000000000000dddddddd = anyclut.png\r\n"
           "00000000eeeeeeee00000000 = anydata.png\r\n"
           "00000000ffffffff = short.png\r\n"
           "0000000011111111 22222222 = bad.png\n"
           "***COME BACK TO IT LATER = whatever.png\n"
           "00000000aaaaaaaabbbbbbbb = second-line-loses.png\n"
           "000000003333333344444444 =\n"
           "000000005555555566666666_1 = mip1.png\n"
           "00000000777777778888888 = seven.png\n"
           "000000009999999900000001 = missing.png\n"
           "[hashranges]\n"
           "0x08A00000,512,512 = 480,272\n"
           "[filtering]\n"
           "00000000aaaaaaaabbbbbbbb = nearest\n"
           "[games]\n"
           "NPJH50332 = textures.ini\n");
    const char *files[] = { "exact.png", "sub/Upper.png", "anyclut.png", "anydata.png", "short.png" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        snprintf(p, sizeof p, "%s/%s", dir, files[i]);
        put(p, "not really a png");
    }
    const int n = tpack_load_dir(dir);
    CHECK(n == 7, "7 entries kept (got %d): exact, Upper, anyclut, anydata, short, empty, missing", n);
    CHECK(!strcmp(name_of(tpack_lookup_key(K(0, 0xaaaaaaaa, 0xbbbbbbbb))), "exact.png"), "an exact key (%s); the first line wins",
          name_of(tpack_lookup_key(K(0, 0xaaaaaaaa, 0xbbbbbbbb))));
    CHECK(!strcmp(name_of(tpack_lookup_key(K(0, 0xaaaaaaaa, 0xcccccccc))), "Upper.png"), "upper-case hex, a subfolder");
    CHECK(!strcmp(name_of(tpack_lookup_key(K(0x08A12340, 0xaaaaaaaa, 0xbbbbbbbb))), "exact.png"), "address 00000000 = any address");
    CHECK(!strcmp(name_of(tpack_lookup_key(K(0, 0x12345678, 0xdddddddd))), "anyclut.png"), "CLUT 00000000 = any CLUT");
    CHECK(!strcmp(name_of(tpack_lookup_key(K(0, 0xeeeeeeee, 0x12345678))), "anydata.png"), "data 00000000 = any data");
    CHECK(!strcmp(name_of(tpack_lookup_key(K(0, 0xffffffff, 0x0badf00d))), "short.png"), "a 16-digit key: address and CLUT, any data");
    CHECK(tpack_lookup_key(K(0, 0x33333333, 0x44444444)) == -1, "\"key =\" with no file: never replaced");
    CHECK(tpack_lookup_key(K(0, 0x55555555, 0x66666666)) == -1, "mip level 1 entries are left out (the port makes mipmaps)");
    CHECK(tpack_lookup_key(K(0, 0x11111111, 0x22222222)) == -1, "a key with a space is refused");
    CHECK(tpack_lookup_key(K(0, 0x12121212, 0x34343434)) == -1, "an unknown key");
    const int miss = tpack_lookup_key(K(0, 0x99999999, 1));
    CHECK(miss >= 0 && !tpack_image_present(miss), "a named file that is not there is known as missing");
    CHECK(tpack_match(K(0, 0x99999999, 1), 0) == -1,
          "a texture whose pack image is missing is not replaced (drawn and upscaled as without a pack)");
    CHECK(tpack_match(K(0, 0xaaaaaaaa, 0xbbbbbbbb), 0) >= 0, "a texture whose pack image is there is replaced");
    CHECK(tpack_smooth_image(64, 32, 64, 32), "a pack image the game's size is smoothed to 4x");
    CHECK(tpack_smooth_image(32, 16, 64, 32), "a pack image smaller than the game's is smoothed to 4x");
    CHECK(!tpack_smooth_image(128, 64, 64, 32), "a larger pack image (HD) is drawn as it is");
    CHECK(!tpack_smooth_image(128, 32, 64, 32), "a pack image wider than the game's is drawn as it is");
    CHECK(!tpack_smooth_image(64, 32, 0, 0), "the game's size not known: drawn as it is");
    const int ex = tpack_lookup_key(K(0, 0xaaaaaaaa, 0xbbbbbbbb));
    CHECK(tpack_image_present(ex), "a file that is there is present");
    CHECK(tpack_filter(ex) == 1, "[filtering] nearest for that key (%d)", tpack_filter(ex));
    CHECK(tpack_images() == 6, "6 distinct images (%d)", tpack_images());
}

static void test_key_of(void) {
    /* The key of a texture from its bytes, by what the experiments found (texture_pack.c). */
    uint8_t data[512];
    for (int i = 0; i < 512; i++) data[i] = (uint8_t)(i * 7 + 1);
    const tpack_key a = tpack_key_of(data, sizeof data, NULL, 0, 0, 0x08800000, 32, 32);
    const tpack_key b = tpack_key_of(data, sizeof data, NULL, 0, 0, 0x08900000, 32, 32);
    CHECK(a.addr == 0 && b.addr == 0, "ignoreAddress: the address part is 0");
    CHECK(a.data == b.data && a.clut == b.clut, "the same bytes, the same key");
    CHECK(a.clut == (5u | 5u << 8), "no CLUT: the CLUT part is the size code (log2 w | log2 h << 8): %08x", a.clut);
    uint8_t pal[64];
    for (int i = 0; i < 64; i++) pal[i] = (uint8_t)(i * 13 + 5);
    const tpack_key p1 = tpack_key_of(data, sizeof data, pal, sizeof pal, 0x00FF03, 0, 32, 32);
    CHECK(p1.clut == ((5u | 5u << 8) ^ 0xC500FF03u ^ XXH32(pal, sizeof pal, 0xC0108888u)),
          "with a CLUT: size code ^ (0xC5000000 | CMODE) ^ XXH32(CLUT, seed 0xC0108888): %08x", p1.clut);
    CHECK(p1.data == a.data, "the CLUT does not change the data part");
    CHECK(tpack_key_of(data, sizeof data, pal, sizeof pal, 0x00FF02, 0, 32, 32).clut != p1.clut, "another CLUT mode, another CLUT part");
    pal[7] ^= 1;
    CHECK(tpack_key_of(data, sizeof data, pal, sizeof pal, 0x00FF03, 0, 32, 32).clut != p1.clut, "another palette, another CLUT part");
    CHECK(tpack_key_of(data, sizeof data, pal, 0, 0x00FF03, 0, 32, 32).clut == 0, "a CLUT of unknown length: the CLUT part is not known (0)");
    data[100] ^= 1;
    const tpack_key c = tpack_key_of(data, sizeof data, NULL, 0, 0, 0x08800000, 32, 32);
    CHECK(c.data != a.data, "a changed byte changes the data part");
}

static void test_user_pack(const char *dir) {
    const int n = tpack_load_dir(dir);
    printf("a real pack %s: %d entries, %d images\n", dir, n, tpack_images());
    CHECK(n > 2900, "a real textures.ini: %d entries (3,041 lines; 20 are not keys; repeated keys count once)", n);
    int present = 0;
    for (int i = 0; i < tpack_images(); i++) present += tpack_image_present(i);
    printf("  %d of %d images present\n", present, tpack_images());
    CHECK(present > 2700 && present < tpack_images(), "most images present, some missing (%d of %d)", present, tpack_images());
    const int logo = tpack_lookup_key(K(0, 0xd13ed24f, 0x58ce8d77));
    CHECK(logo >= 0 && strstr(tpack_image_path(logo), "brandlogos.png"), "the brand logos' key finds UI/brandlogos.png");
    const int portrait = tpack_lookup_key(K(0, 0x45a1f895, 0x12345678));
    CHECK(portrait >= 0 && strstr(tpack_image_path(portrait), "weapon_shopkeeper.png"), "a 16-digit key (a portrait) matches any data");
    const int floor = tpack_lookup_key(K(0, 0x0badcafe, 0x81875f4d));
    CHECK(floor >= 0 && strstr(tpack_image_path(floor), "metro_floor.png"), "a key with CLUT 00000000 matches any CLUT");
}

/* Textures the game uploaded (PSP2I_TEXTURE_PACK_PROBE=dump writes them to logs\), keyed as the
 * renderers do, against a real pack: the key computation on known textures. */
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  define DUMP_SEP "\\"
#else
#  include <dirent.h>
#  define DUMP_SEP "/"
#endif
/* The probe dumps' file names in dir (texture_pack_probe.*.bin), at most max; how many. */
static int dump_names(const char *dir, char (*names)[260], int max) {
    int n = 0;
#ifdef _WIN32
    char pat[1200];
    snprintf(pat, sizeof pat, "%s\\texture_pack_probe.*.bin", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do { if (n < max) snprintf(names[n++], 260, "%s", fd.cFileName); } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        const size_t l = strlen(e->d_name);
        if (!strncmp(e->d_name, "texture_pack_probe.", 19) && l > 4 && !strcmp(e->d_name + l - 4, ".bin") && n < max)
            snprintf(names[n++], 260, "%s", e->d_name);
    }
    closedir(d);
#endif
    return n;
}
static void test_dumps(const char *dir) {
    static const int BPP[8] = { 16, 16, 16, 32, 4, 8, 16, 32 };
    enum { MAX_DUMPS = 4096 };
    char (*names)[260] = (char (*)[260])malloc((size_t)MAX_DUMPS * 260);
    const int count = names ? dump_names(dir, names, MAX_DUMPS) : 0;
    int n = 0, found = 0, ambiguous = 0, logo = -1, shadow = -1, paletted = 0, exact = 0;
    {
        for (int fi = 0; fi < count; fi++) {
            const char *name = names[fi];
            unsigned addr, w, hh, bufw, psm, swz, cm, ld;
            int idx;
            if (sscanf(name, "texture_pack_probe.%d_%8X_%ux%u_b%u_p%u_s%u_c%6X_l%u", &idx, &addr, &w, &hh, &bufw, &psm, &swz, &cm, &ld) != 9 || psm > 7) continue;
            char p[1400];
            snprintf(p, sizeof p, "%s" DUMP_SEP "%s", dir, name);
            FILE *f = fopen(p, "rb");
            if (!f) continue;
            fseek(f, 0, SEEK_END);
            const long len = ftell(f);
            rewind(f);
            uint8_t *b = (uint8_t *)malloc((size_t)len);
            const size_t got = fread(b, 1, (size_t)len, f);
            fclose(f);
            const uint32_t bytes = (bufw ? bufw : w) * hh * (uint32_t)BPP[psm] / 8;
            if (got < bytes) { free(b); continue; }
            /* the dump ends with 2048 bytes of guest memory at the CLUT address and the GE's 1024-byte
             * CLUT copy; ld is how many bytes the last CLUT load copied */
            const int clut = psm >= 4 && psm <= 7;
            const uint8_t *cl = clut && got >= bytes + 3072 && ld && ld <= 1024 ? b + got - 1024 : NULL;
            const tpack_key k = tpack_key_of(b, bytes, cl, cl ? ld : 0, cm, addr, w, hh);
            const int id = tpack_match(k, clut);
            if (cl) { paletted++; if (tpack_lookup_key(k) >= 0) exact++; }
            n++;
            if (id >= 0) found++;
            if (id == -2) ambiguous++;
            if (addr == 0x0879C200u) logo = id;
            if (addr == 0x09341B20u) shadow = id;
            free(b);
        }
    }
    free(names);
    printf("dumped textures: %d, found in the pack %d, palettes ambiguous %d; paletted %d, %d of them by their exact key\n", n, found, ambiguous, paletted, exact);
    CHECK(paletted == 0 || exact > 0, "paletted textures are found by their exact key, CLUT part included (%d of %d)", exact, paletted);
    CHECK(n > 0, "dumps in %s", dir);
    CHECK(found * 3 > n, "a good part of the textures on the route are in the pack (%d of %d)", found, n);
    if (logo != -1) CHECK(logo >= 0 && strstr(tpack_image_path(logo), "brandlogos.png"), "the title's brand logos (0x0879C200): %s", name_of(logo));
    if (shadow != -1) CHECK(shadow >= 0 && strstr(tpack_image_path(shadow), "entityshadow.png"), "the shadow texture (0x09341B20): %s", name_of(shadow));
}

int main(void) {
    char root[200];
    snprintf(root, sizeof root, "test_texture_pack_%lu_%lu", (unsigned long)time(NULL), (unsigned long)getpid());
    test_synthetic(root);
    test_key_of();
    const char *user = getenv("PSP2I_TEST_TEXTURE_PACK");
    if (user && user[0]) test_user_pack(user);
    else printf("a real pack: SKIPPED (set PSP2I_TEST_TEXTURE_PACK)\n");
    const char *dumps = getenv("PSP2I_TEST_TEXTURE_DUMPS");
    if (user && user[0] && dumps && dumps[0]) test_dumps(dumps);
    else printf("the game's textures: SKIPPED (set PSP2I_TEST_TEXTURE_PACK and PSP2I_TEST_TEXTURE_DUMPS)\n");
    if (failures) { printf("test_texture_pack: %d of %d checks failed\n", failures, checks); return 1; }
    printf("test_texture_pack: all %d checks passed\n", checks);
    return 0;
}
