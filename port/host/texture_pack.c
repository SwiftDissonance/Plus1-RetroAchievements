/* Texture packs in PPSSPP's format, from its published documentation only
 * (https://www.ppsspp.org/docs/reference/texture-replacement/): textures.ini's [options],
 * [hashes], [hashranges] and [filtering]; keys "AAAAAAAACCCCCCCCTTTTTTTT" (address, CLUT,
 * data; 00000000 = any) with an optional "_<mip level>". How the key is made from a texture
 * was found by experiment against a large pack. */

#include "texture_pack.h"
#include "gamelog.h"
#include "texscale.h"

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define XXH_INLINE_ALL
#include "../third_party/xxhash/xxhash.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "../third_party/stb/stb_image.h"

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
typedef SRWLOCK tp_lock;
typedef CONDITION_VARIABLE tp_cond;
#  define LOCK_INIT(l)  InitializeSRWLock(l)
#  define LOCK(l)       AcquireSRWLockExclusive(l)
#  define UNLOCK(l)     ReleaseSRWLockExclusive(l)
#  define COND_INIT(c)  InitializeConditionVariable(c)
#  define COND_WAKE(c)  WakeAllConditionVariable(c)
static void cond_wait_ms(tp_cond *c, tp_lock *l, unsigned ms) { SleepConditionVariableSRW(c, l, ms, 0); }
static uint64_t now_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)(t.QuadPart / f.QuadPart * 1000000 + t.QuadPart % f.QuadPart * 1000000 / f.QuadPart);
}
#else
#  include <pthread.h>
#  include <time.h>
#  include <unistd.h>
typedef pthread_mutex_t tp_lock;
typedef pthread_cond_t tp_cond;
#  define LOCK_INIT(l)  pthread_mutex_init(l, NULL)
#  define LOCK(l)       pthread_mutex_lock(l)
#  define UNLOCK(l)     pthread_mutex_unlock(l)
#  define COND_INIT(c)  pthread_cond_init(c, NULL)
#  define COND_WAKE(c)  pthread_cond_broadcast(c)
static void cond_wait_ms(tp_cond *c, tp_lock *l, unsigned ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (long)(ms % 1000) * 1000000L;
    t.tv_sec += ms / 1000 + t.tv_nsec / 1000000000L;
    t.tv_nsec %= 1000000000L;
    pthread_cond_timedwait(c, l, &t);
}
static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
#endif

#define GAME_ID "NPJH50332"

/* ---- the pack ---- */

enum { HASH_QUICK, HASH_XXH32, HASH_XXH64 };
enum { ST_IDLE, ST_QUEUED, ST_LOADING, ST_READY, ST_UPLOADING, ST_MISSING, ST_FAILED };

typedef struct {
    tpack_key k;
    int image;            /* -1: "key =" with no file: never replaced */
} tp_entry;

typedef struct {
    char    *path;
    int      present;     /* the file exists */
    int      filter;
    uint32_t gw, gh;      /* the game's texture it replaces (the first one found): a pack image no
                             larger is smoothed to 4x when it is loaded (texture_scaling=on) */
    int      missing_seen;
    /* the loader (under g_lock) */
    int      state;
    uint8_t *px;
    size_t   bytes;
    int      levels;
    uint32_t w[TPACK_LEVELS], h[TPACK_LEVELS];
    size_t   off[TPACK_LEVELS];
    uint64_t asked;       /* the request's order, newest highest */
    /* the render thread */
    uint64_t first_frame; /* the frame it was first wanted (0: not yet) */
    int      on_time;     /* ready by the end of that frame's wait */
    int      drawn;
    size_t   gpu_bytes;
    uint64_t gpu_frame;   /* last drawn */
} tp_image;

typedef struct { uint32_t addr, w, h, nw, nh; } tp_range;
typedef struct { tpack_key k; int filter; } tp_filter;

static char      g_dir[1100];
static int       g_on, g_hash = HASH_QUICK, g_ignore_addr, g_reduce, g_version;
static tp_entry *g_ent;
static int       g_nent;
static int      *g_slot;            /* open addressing over g_ent */
static uint32_t  g_slot_mask;
static tp_image *g_img;
static int       g_nimg, g_img_cap;
static tp_range *g_range;
static int       g_nrange;
static tp_filter *g_filt;
static int       g_nfilt;
static int       g_bad_lines, g_mip_entries, g_short_keys, g_empty_entries, g_other_sections;
static uint32_t *g_tsort;
static int cmp_u32(const void *a, const void *b);

static uint32_t key_slot(tpack_key k) {
    uint64_t h = (uint64_t)k.addr * 0x9E3779B97F4A7C15ull ^ (uint64_t)k.clut * 0xC2B2AE3D27D4EB4Full ^ k.data;
    h ^= h >> 31;
    h *= 0xFF51AFD7ED558CCDull;
    return (uint32_t)(h >> 32);
}

static int same_key(tpack_key a, tpack_key b) { return a.addr == b.addr && a.clut == b.clut && a.data == b.data; }

static int find_exact(tpack_key k) {
    if (!g_slot) return -1;
    for (uint32_t s = key_slot(k) & g_slot_mask;; s = (s + 1) & g_slot_mask) {
        const int e = g_slot[s];
        if (e < 0) return -1;
        if (same_key(g_ent[e].k, k)) return e;
    }
}

/* PPSSPP's wildcards: a part that is 00000000 in the pack's key matches anything. */
static int find_entry(tpack_key k) {
    const tpack_key tries[7] = {
        { k.addr, k.clut, k.data }, { 0, k.clut, k.data }, { k.addr, 0, k.data }, { k.addr, k.clut, 0 },
        { 0, 0, k.data }, { 0, k.clut, 0 }, { k.addr, 0, 0 },
    };
    for (int i = 0; i < 7; i++) {
        if (i > 0 && same_key(tries[i], tries[i - 1])) continue;
        const int e = find_exact(tries[i]);
        if (e >= 0) return e;
    }
    return -1;
}

static int parse_key(const char *s, tpack_key *k, int *mip) {
    uint32_t part[3] = { 0, 0, 0 };
    int n = 0;
    *mip = 0;
    for (; isxdigit((unsigned char)*s) && n < 24; s++, n++) {
        const int v = isdigit((unsigned char)*s) ? *s - '0' : tolower((unsigned char)*s) - 'a' + 10;
        part[n / 8] = part[n / 8] << 4 | (uint32_t)v;
    }
    if (n == 0 || n % 8) return -1;
    if (*s == '_') { s++; if (!isdigit((unsigned char)*s)) return -1; *mip = atoi(s); while (isdigit((unsigned char)*s)) s++; }
    while (*s == ' ' || *s == '\t') s++;
    if (*s) return -1;
    k->addr = part[0]; k->clut = part[1]; k->data = part[2];
    return n;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') { s[n - 1] = '\0'; s++; }
    return s;
}

static int is_true(const char *v) { return !strcmp(v, "true") || !strcmp(v, "True") || !strcmp(v, "TRUE") || !strcmp(v, "1"); }

static int image_of(const char *rel) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", g_dir, rel);
    for (int i = 0; i < g_nimg; i++) {
#ifdef _WIN32
        if (!_stricmp(g_img[i].path, path)) return i;
#else
        if (!strcmp(g_img[i].path, path)) return i;
#endif
    }
    if (g_nimg == g_img_cap) {
        g_img_cap = g_img_cap ? g_img_cap * 2 : 1024;
        g_img = (tp_image *)realloc(g_img, (size_t)g_img_cap * sizeof *g_img);
    }
    tp_image *m = &g_img[g_nimg];
    memset(m, 0, sizeof *m);
    m->path = (char *)malloc(strlen(path) + 1);
    strcpy(m->path, path);
    struct stat st;
    m->present = stat(path, &st) == 0;
    m->state = m->present ? ST_IDLE : ST_MISSING;
    return g_nimg++;
}

static void free_pack(void) {
    for (int i = 0; i < g_nimg; i++) { free(g_img[i].path); free(g_img[i].px); }
    free(g_img); free(g_ent); free(g_slot); free(g_range); free(g_filt);
    g_img = NULL; g_ent = NULL; g_slot = NULL; g_range = NULL; g_filt = NULL;
    g_nimg = g_nent = g_nrange = g_nfilt = g_img_cap = 0;
    g_bad_lines = g_mip_entries = g_short_keys = g_empty_entries = g_other_sections = 0;
}

int tpack_load_dir(const char *dir) {
    free_pack();
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    char ini[1200];
    snprintf(ini, sizeof ini, "%s/textures.ini", dir);
    FILE *f = fopen(ini, "rb");
    if (!f) return -1;
    g_hash = HASH_QUICK; g_ignore_addr = 0; g_reduce = 0; g_version = 0;
    char line[2048], sec[32] = "";
    int cap = 0, rcap = 0, fcap = 0;
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        if ((uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) s += 3;
        s = trim(s);
        if (!*s || *s == '#' || *s == ';') continue;
        if (*s == '[') {
            snprintf(sec, sizeof sec, "%s", s);
            for (char *c = sec; *c; c++) *c = (char)tolower((unsigned char)*c);
            if (strcmp(sec, "[options]") && strcmp(sec, "[hashes]") && strcmp(sec, "[hashranges]") && strcmp(sec, "[filtering]"))
                g_other_sections++;
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) { g_bad_lines++; continue; }
        *eq = '\0';
        char *name = trim(s), *value = trim(eq + 1);
        if (!strcmp(sec, "[options]")) {
            if (!strcmp(name, "version")) g_version = atoi(value);
            else if (!strcmp(name, "hash")) g_hash = !strcmp(value, "xxh64") ? HASH_XXH64 : !strcmp(value, "xxh32") ? HASH_XXH32 : HASH_QUICK;
            else if (!strcmp(name, "ignoreAddress")) g_ignore_addr = is_true(value);
            else if (!strcmp(name, "reduceHash")) g_reduce = is_true(value);
        } else if (!strcmp(sec, "[hashes]")) {
            tpack_key k;
            int mip, n = parse_key(name, &k, &mip);
            if (n < 0) { g_bad_lines++; continue; }
            if (mip > 0) { g_mip_entries++; continue; }   /* level 0 only: the port makes the mipmaps */
            if (n < 24) g_short_keys++;
            if (find_exact(k) >= 0) continue;              /* the first line wins */
            if (g_nent == cap) {
                cap = cap ? cap * 2 : 4096;
                g_ent = (tp_entry *)realloc(g_ent, (size_t)cap * sizeof *g_ent);
                free(g_slot);
                g_slot_mask = 1;
                while (g_slot_mask < (uint32_t)cap * 2) g_slot_mask <<= 1;
                g_slot = (int *)malloc((size_t)g_slot_mask * sizeof *g_slot);
                memset(g_slot, 0xFF, (size_t)g_slot_mask * sizeof *g_slot);
                g_slot_mask--;
                for (int i = 0; i < g_nent; i++) {
                    uint32_t q = key_slot(g_ent[i].k) & g_slot_mask;
                    while (g_slot[q] >= 0) q = (q + 1) & g_slot_mask;
                    g_slot[q] = i;
                }
            }
            g_ent[g_nent].k = k;
            g_ent[g_nent].image = *value ? image_of(value) : -1;
            if (!*value) g_empty_entries++;
            uint32_t q = key_slot(k) & g_slot_mask;
            while (g_slot[q] >= 0) q = (q + 1) & g_slot_mask;
            g_slot[q] = g_nent++;
        } else if (!strcmp(sec, "[hashranges]")) {
            unsigned a, w, h, nw, nh;
            if (sscanf(name, "%x,%u,%u", &a, &w, &h) != 3 || sscanf(value, "%u,%u", &nw, &nh) != 2) { g_bad_lines++; continue; }
            if (g_nrange == rcap) { rcap = rcap ? rcap * 2 : 16; g_range = (tp_range *)realloc(g_range, (size_t)rcap * sizeof *g_range); }
            tp_range r = { a & 0x0FFFFFFFu, w, h, nw, nh };
            g_range[g_nrange++] = r;
        } else if (!strcmp(sec, "[filtering]")) {
            tpack_key k;
            int mip;
            if (parse_key(name, &k, &mip) < 0) { g_bad_lines++; continue; }
            const int fm = !strcmp(value, "nearest") ? 1 : !strcmp(value, "linear") ? 2 : 0;
            if (g_nfilt == fcap) { fcap = fcap ? fcap * 2 : 16; g_filt = (tp_filter *)realloc(g_filt, (size_t)fcap * sizeof *g_filt); }
            g_filt[g_nfilt].k = k; g_filt[g_nfilt].filter = fm; g_nfilt++;
        }
    }
    fclose(f);
    for (int i = 0; i < g_nfilt; i++) {
        const int e = find_entry(g_filt[i].k);
        if (e >= 0 && g_ent[e].image >= 0) g_img[g_ent[e].image].filter = g_filt[i].filter;
    }
    free(g_tsort);
    g_tsort = (uint32_t *)malloc((size_t)(g_nent ? g_nent : 1) * sizeof *g_tsort);
    for (int i = 0; g_tsort && i < g_nent; i++) g_tsort[i] = g_ent[i].k.data;
    if (g_tsort) qsort(g_tsort, (size_t)g_nent, sizeof *g_tsort, cmp_u32);
    return g_nent;
}

int tpack_lookup_key(tpack_key k) {
    const int e = find_entry(k);
    return e < 0 ? -1 : g_ent[e].image;
}
const char *tpack_image_path(int id) { return id >= 0 && id < g_nimg ? g_img[id].path : NULL; }
int tpack_image_present(int id) { return id >= 0 && id < g_nimg && g_img[id].present; }
int tpack_smooth_image(uint32_t w, uint32_t h, uint32_t game_w, uint32_t game_h) {
    return w && h && game_w && game_h && w <= game_w && h <= game_h;
}
int tpack_images(void) { return g_nimg; }
int tpack_on(void) { return g_on; }
int tpack_filter(int id) { return id >= 0 && id < g_nimg ? g_img[id].filter : 0; }

/* ---- the key of a texture ----
 *
 * Found by experiment against a large pack: game textures
 * were matched to pack images by their content (a decoded texture against each image scaled
 * down), which gave exact keys for 64 textures; an exhaustive search over the 2^32 seeds then
 * found the data part:
 *   TTTTTTTT = the low 32 bits of XXH64(texture bytes, seed 0xBACD7814), over the level-0
 *              texture as stored: bufw * h * bits per pixel / 8 bytes (5 of 2^32 seeds give
 *              one texture's value, one of them also the other's);
 *   CCCCCCCC = log2(w) | log2(h) << 8 for a texture without a CLUT (00000606 for 64x64);
 *              with a CLUT, that size code XOR the GE's CLUT mode command word (0xC5000000 | the
 *              CMODE parameter: format, shift, mask, start) XOR XXH32(the CLUT bytes the last CLUT
 *              load copied, that many bytes, seed 0xC0108888). Found by trying candidate hashes,
 *              seeds and mixes against 101 exact pairs from the clip-shop route (paletted textures
 *              whose data part the pack lists with one CLUT value): all 101 fit.
 * A texture with a CLUT whose exact key is not in the pack is still matched by its data part
 * alone, when the pack lists a single CLUT value for that data (a palette the pack does not list
 * then gets the listed image); with several, it is left as it is. */

#define DATA_SEED 0xBACD7814u
#define CLUT_SEED 0xC0108888u

static uint32_t log2u(uint32_t v) { uint32_t n = 0; while (v > 1) { v >>= 1; n++; } return n; }

static uint32_t hash32(const uint8_t *p, uint32_t n) {
    if (g_hash == HASH_XXH32) return XXH32(p, n, DATA_SEED);   /* not checked against a pack */
    return (uint32_t)XXH64(p, n, DATA_SEED);
}

tpack_key tpack_key_of(const uint8_t *data, uint32_t data_len, const uint8_t *clut, uint32_t clut_len,
                           uint32_t clut_mode, uint32_t addr, uint32_t w, uint32_t h) {
    tpack_key k;
    k.addr = g_ignore_addr ? 0 : addr;
    k.data = data && data_len ? hash32(data, data_len) : 0;
    k.clut = log2u(w) | log2u(h) << 8;
    if (clut) k.clut = clut_len ? k.clut ^ (0xC5000000u | (clut_mode & 0xFFFFFFu)) ^ XXH32(clut, clut_len, CLUT_SEED) : 0;
    return k;
}

/* The pack's image for a texture with a CLUT, by its data part: the entry of that data hash
 * (address 0 or this one), when all such entries name one CLUT value. -2: several. */
static int lookup_by_data(uint32_t addr, uint32_t data) {
    int e = -1;
    for (int i = 0; i < g_nent; i++) {
        const tp_entry *x = &g_ent[i];
        if (x->k.data != data || (x->k.addr && x->k.addr != addr)) continue;
        if (e >= 0 && g_ent[e].k.clut != x->k.clut) return -2;
        if (e < 0) e = i;
    }
    return e;
}

/* A sorted list of the data parts, for a quick "not in the pack". */
static int cmp_u32(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}
static int data_in_pack(uint32_t t) { return g_tsort && bsearch(&t, g_tsort, (size_t)g_nent, sizeof t, cmp_u32) != NULL; }

/* The entry for a texture's key: exact (with PPSSPP's wildcards); for a texture with a CLUT
 * whose exact key is not listed (or not known: CLUT part 0), by the data part; -1 none, -2
 * several palettes listed for that data. */
static int match_entry(tpack_key k, int has_clut) {
    if (!data_in_pack(k.data)) return -1;
    const int e = k.clut ? find_entry(k) : -1;
    return e >= 0 || !has_clut ? e : lookup_by_data(k.addr, k.data);
}

static const int BPP[11] = { 16, 16, 16, 32, 4, 8, 16, 32, 4, 8, 8 };

/* The bytes the key covers: the level-0 texture as stored, rows of the buffer width. */
static uint32_t data_bytes(int psm, uint32_t w, uint32_t h, uint32_t bufw) {
    if (psm >= 8 && psm <= 10) {
        const uint32_t bw = (bufw ? bufw : w) / 4, bh = h / 4;
        return (bw ? bw : 1) * (bh ? bh : 1) * (psm == 8 ? 8u : 16u);
    }
    const uint32_t bw = bufw ? bufw : w;
    return bw * h * (uint32_t)BPP[psm > 10 ? 3 : psm] / 8;
}

/* ---- the probe (PSP2I_TEXTURE_PACK_PROBE=1: a line per texture hashed in logs\texture_pack_probe.txt;
 * =dump: also the first textures' bytes, the guest memory at the CLUT address and the CLUT,
 * logs\texture_pack_probe.NNN_<addr>_<w>x<h>_b<bufw>_p<psm>_s<swz>_c<cmode>_l<clut bytes>.bin) ---- */

static FILE *g_probe;
static char g_probe_base[1200];
static int g_probe_lines;

static void probe(const psp_gpu_state *st, uint32_t addr, uint32_t w, uint32_t h, uint32_t bufw, int psm,
                  tpack_key k, int e) {
    if (!g_probe || g_probe_lines > 20000) return;
    const uint32_t cmode = psp_gpu_reg(0xC5);
    uint32_t loaded = 0;
    const uint8_t *clut = psp_gpu_clut_view(&loaded);
    fprintf(g_probe, "%s 0x%08X %ux%u bufw %u psm %d swz %d cmode 0x%06X clut %u key %08x%08x%08x%s%s\n",
            e >= 0 ? "MATCH" : e == -2 ? "AMBIG" : "miss ", addr, w, h, bufw, psm, st->tex_swz, cmode, loaded,
            k.addr, k.clut, k.data, e >= 0 && g_ent[e].image >= 0 ? " -> " : "",
            e >= 0 && g_ent[e].image >= 0 ? g_img[g_ent[e].image].path + strlen(g_dir) + 1 : "");
    static int dumped;
    const char *pv = getenv("PSP2I_TEXTURE_PACK_PROBE");
    const uint32_t n = 2 * data_bytes(psm, w > bufw ? w : bufw, h, w > bufw ? w : bufw);
    if (pv && !strcmp(pv, "dump") && (dumped < 40 || (dumped < 400 && n <= 2 * 16384))) {
        const uint8_t *p = psp_gpu_mem_view(addr, n);
        char fn[1300];
        snprintf(fn, sizeof fn, "%s.%03d_%08X_%ux%u_b%u_p%d_s%d_c%06X_l%u.bin", g_probe_base, dumped, addr, w, h, bufw, psm, st->tex_swz, cmode, loaded);
        FILE *d = p ? fopen(fn, "wb") : NULL;
        const uint32_t cbp = (psp_gpu_reg(0xB0) & 0xFFFFF0u) | ((psp_gpu_reg(0xB1) & 0x0F0000u) << 8);
        const uint8_t *cm = psp_gpu_mem_view(cbp, 2048);
        static const uint8_t zero[2048];
        if (d) { fwrite(p, 1, n, d); fwrite(cm ? cm : zero, 1, 2048, d); fwrite(clut, 1, 1024, d); fclose(d); dumped++; }
    }
    g_probe_lines++;
    if (g_probe_lines % 64 == 0) fflush(g_probe);
}

/* ---- statistics ---- */

static struct {
    uint64_t lookups, matched, ambiguous, wanted_images, loaded, failed, bytes_loaded, decode_us;
    uint64_t ready_first, late_first, missing_wanted, waited_us, waits, uploads, upload_bytes, evicted, smoothed;
    size_t cpu_bytes, cpu_peak, gpu_bytes, gpu_peak;
    int drawn_images;
} S;

/* The image an entry replaces its texture with, or -1: none ("key =" with no file), or an
 * image the pack names but its folder lacks -- then the game's texture is drawn (and
 * upscaled) as without a pack, never the raw texture in place of a missing image. */
static int image_for(int e) {
    if (e < 0 || g_ent[e].image < 0) return -1;
    tp_image *m = &g_img[g_ent[e].image];
    if (!m->present) {
        if (!m->missing_seen) { m->missing_seen = 1; S.missing_wanted++; }
        return -1;
    }
    return g_ent[e].image;
}

int tpack_match(tpack_key k, int has_clut) {
    const int e = match_entry(k, has_clut);
    return e == -2 ? -2 : image_for(e);
}

int tpack_find(const psp_gpu_state *st) {
    if (!g_on || !st->tex) return -1;
    const uint32_t addr = st->tex_addr, w = st->tex_w, h = st->tex_h, bufw = st->tex_bufw;
    const int psm = st->tex_psm;
    if (psm < 0 || psm > 10) return -1;
    uint32_t hw = w, hh = h;
    for (int i = 0; i < g_nrange; i++)
        if (g_range[i].addr == (addr & 0x0FFFFFFFu) && g_range[i].w == w && g_range[i].h == h) { hw = g_range[i].nw; hh = g_range[i].nh; }
    uint32_t n = data_bytes(psm, hw, hh, bufw);
    if (g_reduce) n /= 2;
    const uint8_t *p = psp_gpu_mem_view(addr, n);
    if (!p) return -1;
    const int has_clut = psm >= 4 && psm <= 7;
    uint32_t clut_len = 0;
    const uint8_t *clut = has_clut ? psp_gpu_clut_view(&clut_len) : NULL;
    if (clut_len > 1024) clut_len = 1024;
    const tpack_key k = tpack_key_of(p, n, clut, clut_len, psp_gpu_reg(0xC5), addr & 0x0FFFFFFFu, w, h);
    S.lookups++;
    const int e = match_entry(k, has_clut);
    if (g_probe) probe(st, addr, w, h, bufw, psm, k, e);
    if (e == -2) { S.ambiguous++; return -1; }
    const int id = image_for(e);
    if (id < 0) return -1;
    tp_image *m = &g_img[id];
    if (!m->gw) { m->gw = w; m->gh = h; }       /* before it is first queued: the loader reads it then */
    S.matched++;
    return id;
}

int tpack_find_quiet(const psp_gpu_state *st) {
    const uint64_t lookups = S.lookups, matched = S.matched, ambiguous = S.ambiguous;   /* only these: the loader thread owns the rest */
    FILE *probe = g_probe;
    g_probe = NULL;
    const int id = tpack_find(st);
    g_probe = probe;
    S.lookups = lookups; S.matched = matched; S.ambiguous = ambiguous;
    return id;
}

/* ---- the loader ---- */

static tp_lock  g_lock;
static tp_cond  g_cond, g_done;
static int     *g_stack;           /* image ids, the newest request on top */
static int      g_nstack, g_stack_cap;
static uint64_t g_order;
static int      g_quit, g_nthreads;
static size_t   g_cpu_budget = (size_t)512 << 20, g_gpu_budget = (size_t)1024 << 20;
static size_t   g_upload_budget = (size_t)4 << 20;   /* per frame, in slices (the renderers) */
static unsigned g_wait_us = 0;   /* PSP2I_TEXTURE_PACK_WAIT_US: waiting cost slow frames for few images on time (STATUS) */
static uint64_t g_frame, g_frame_wait_us, g_frame_upload;
static int      g_frame_uploads;

static void stack_remove(int id) {
    for (int i = 0; i < g_nstack; i++)
        if (g_stack[i] == id) { memmove(g_stack + i, g_stack + i + 1, (size_t)(g_nstack - i - 1) * sizeof *g_stack); g_nstack--; return; }
}

static void stack_push(int id) {
    stack_remove(id);
    if (g_nstack == g_stack_cap) {
        g_stack_cap = g_stack_cap ? g_stack_cap * 2 : 256;
        g_stack = (int *)realloc(g_stack, (size_t)g_stack_cap * sizeof *g_stack);
    }
    g_stack[g_nstack++] = id;
}

/* Box-filtered levels down to 1x1 after level 0, in one block. */
static uint8_t *with_mips(uint8_t *base, uint32_t w, uint32_t h, tp_image *m) {
    size_t total = 0;
    uint32_t lw = w, lh = h;
    int levels = 0;
    for (;;) {
        m->w[levels] = lw; m->h[levels] = lh; m->off[levels] = total;
        total += (size_t)lw * lh * 4;
        levels++;
        if ((lw == 1 && lh == 1) || levels == TPACK_LEVELS) break;
        lw = lw > 1 ? lw / 2 : 1;
        lh = lh > 1 ? lh / 2 : 1;
    }
    uint8_t *all = (uint8_t *)malloc(total);
    if (!all) { m->levels = 1; m->off[0] = 0; return base; }
    memcpy(all, base, (size_t)w * h * 4);
    stbi_image_free(base);
    for (int l = 1; l < levels; l++) {
        const uint8_t *src = all + m->off[l - 1];
        uint8_t *dst = all + m->off[l];
        const uint32_t sw = m->w[l - 1], sh = m->h[l - 1], dw = m->w[l], dh = m->h[l];
        for (uint32_t y = 0; y < dh; y++) {
            const uint32_t y0 = y * 2 < sh ? y * 2 : sh - 1, y1 = y * 2 + 1 < sh ? y * 2 + 1 : y0;
            for (uint32_t x = 0; x < dw; x++) {
                const uint32_t x0 = x * 2 < sw ? x * 2 : sw - 1, x1 = x * 2 + 1 < sw ? x * 2 + 1 : x0;
                const uint8_t *a = src + ((size_t)y0 * sw + x0) * 4, *b = src + ((size_t)y0 * sw + x1) * 4;
                const uint8_t *c = src + ((size_t)y1 * sw + x0) * 4, *d = src + ((size_t)y1 * sw + x1) * 4;
                uint8_t *o = dst + ((size_t)y * dw + x) * 4;
                for (int ch = 0; ch < 4; ch++) o[ch] = (uint8_t)((a[ch] + b[ch] + c[ch] + d[ch] + 2) >> 2);
            }
        }
    }
    m->levels = levels;
    return all;
}

/* Drops decoded copies nobody has uploaded, least recently asked first, over the budget. */
static void cpu_trim_locked(void) {
    while (S.cpu_bytes > g_cpu_budget) {
        int v = -1;
        for (int i = 0; i < g_nimg; i++)
            if (g_img[i].state == ST_READY && g_img[i].px && (v < 0 || g_img[i].asked < g_img[v].asked)) v = i;
        if (v < 0) return;
        free(g_img[v].px);
        g_img[v].px = NULL;
        S.cpu_bytes -= g_img[v].bytes;
        g_img[v].state = ST_IDLE;
    }
}

#ifdef _WIN32
static DWORD WINAPI worker(LPVOID arg)
#else
static void *worker(void *arg)
#endif
{
    (void)arg;
    LOCK(&g_lock);
    while (!g_quit) {
        if (!g_nstack) { cond_wait_ms(&g_cond, &g_lock, 200); continue; }
        const int id = g_stack[--g_nstack];
        tp_image *m = &g_img[id];
        if (m->state != ST_QUEUED) continue;
        m->state = ST_LOADING;
        char path[1400];
        snprintf(path, sizeof path, "%s", m->path);
        const uint32_t gw = m->gw, gh = m->gh;
        UNLOCK(&g_lock);

        const uint64_t t0 = now_us();
        int w = 0, h = 0, comp = 0;
        uint8_t *px = stbi_load(path, &w, &h, &comp, 4);
        int smoothed = 0;
        if (px && tpack_smooth_image((uint32_t)w, (uint32_t)h, gw, gh) && texscale_enabled()) {
            uint8_t *x4 = texscale_xbr4(px, w, h);             /* as the game's own textures are */
            if (x4) { stbi_image_free(px); px = x4; w *= 4; h *= 4; smoothed = 1; }
        }
        tp_image tmp;
        memset(&tmp, 0, sizeof tmp);
        if (px) px = with_mips(px, (uint32_t)w, (uint32_t)h, &tmp);
        const uint64_t dt = now_us() - t0;

        LOCK(&g_lock);
        S.decode_us += dt;
        if (!px) {
            m->state = ST_FAILED;
            S.failed++;
            gamelog_note("texture pack: %s: %s", path + strlen(g_dir) + 1, stbi_failure_reason() ? stbi_failure_reason() : "cannot load");
        } else {
            m->px = px;
            m->levels = tmp.levels;
            memcpy(m->w, tmp.w, sizeof m->w);
            memcpy(m->h, tmp.h, sizeof m->h);
            memcpy(m->off, tmp.off, sizeof m->off);
            m->bytes = tmp.levels > 1 ? tmp.off[tmp.levels - 1] + (size_t)tmp.w[tmp.levels - 1] * tmp.h[tmp.levels - 1] * 4
                                      : (size_t)w * h * 4;
            m->state = ST_READY;
            S.loaded++;
            S.smoothed += smoothed;
            S.bytes_loaded += m->bytes;
            S.cpu_bytes += m->bytes;
            if (S.cpu_bytes > S.cpu_peak) S.cpu_peak = S.cpu_bytes;
            cpu_trim_locked();
        }
        COND_WAKE(&g_done);
    }
    UNLOCK(&g_lock);
    return 0;
}

static void start_threads(void) {
    LOCK_INIT(&g_lock);
    COND_INIT(&g_cond);
    COND_INIT(&g_done);
    g_quit = 0;
    int n = 2;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (si.dwNumberOfProcessors >= 8) n = 3;
    for (int i = 0; i < n; i++) {
        HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (!t) continue;
        SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
        CloseHandle(t);
        g_nthreads++;
    }
#else
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpus >= 8) n = 3;
    for (int i = 0; i < n; i++) {
        pthread_t t;
        if (pthread_create(&t, NULL, worker, NULL) == 0) { pthread_detach(t); g_nthreads++; }
    }
#endif
}

/* ---- the render thread ---- */

static void new_frame(uint64_t frame) {
    if (frame == g_frame) return;
    g_frame = frame;
    g_frame_wait_us = 0;
    g_frame_upload = 0;
    g_frame_uploads = 0;
}

int tpack_want(int id, uint64_t frame, tpack_pixels *px) {
    if (!g_on || id < 0 || id >= g_nimg) return -1;
    new_frame(frame);
    tp_image *m = &g_img[id];
    const int first = !m->first_frame;
    if (first) { m->first_frame = frame ? frame : 1; S.wanted_images++; }
    LOCK(&g_lock);
    if (m->state == ST_MISSING || m->state == ST_FAILED) {
        UNLOCK(&g_lock);
        if (first) S.missing_wanted++;
        return -1;
    }
    m->asked = ++g_order;
    if (m->state == ST_IDLE) { m->state = ST_QUEUED; stack_push(id); COND_WAKE(&g_cond); }
    else if (m->state == ST_QUEUED) stack_push(id);
    /* A little time in this frame for an image being decoded now. */
    while (m->state == ST_LOADING && g_frame_wait_us < g_wait_us) {
        const uint64_t t0 = now_us();
        const unsigned left = (unsigned)((g_wait_us - g_frame_wait_us + 999) / 1000);
        cond_wait_ms(&g_done, &g_lock, left ? left : 1);
        const uint64_t dt = now_us() - t0;
        g_frame_wait_us += dt;
        S.waited_us += dt;
        S.waits++;
    }
    const int ready = m->state == ST_READY && m->px;
    if (!ready) {
        UNLOCK(&g_lock);
        return 0;
    }
    if (m->first_frame == frame) m->on_time = 1;
    memset(px, 0, sizeof *px);
    px->levels = m->levels;
    for (int l = 0; l < m->levels; l++) { px->w[l] = m->w[l]; px->h[l] = m->h[l]; px->rgba[l] = m->px + m->off[l]; }
    px->bytes = m->bytes;
    m->state = ST_UPLOADING;   /* the renderer uploads it in slices; the pixels stay until tpack_uploaded() */
    g_frame_uploads++;
    UNLOCK(&g_lock);
    return 1;
}

size_t tpack_upload_allowance(uint64_t frame) {
    new_frame(frame);
    return g_frame_upload < g_upload_budget ? g_upload_budget - g_frame_upload : 0;
}

void tpack_upload_spent(size_t bytes) { g_frame_upload += bytes; }

void tpack_uploaded(int id, size_t gpu_bytes) {
    if (id < 0 || id >= g_nimg) return;
    tp_image *m = &g_img[id];
    LOCK(&g_lock);
    if (m->px) { free(m->px); m->px = NULL; S.cpu_bytes -= m->bytes; }
    m->state = ST_IDLE;
    UNLOCK(&g_lock);
    m->gpu_bytes = gpu_bytes;
    S.gpu_bytes += gpu_bytes;
    if (S.gpu_bytes > S.gpu_peak) S.gpu_peak = S.gpu_bytes;
    S.uploads++;
    S.upload_bytes += gpu_bytes;
}

void tpack_drawn(int id, uint64_t frame) {
    if (id < 0 || id >= g_nimg) return;
    tp_image *m = &g_img[id];
    m->gpu_frame = frame;
    if (!m->drawn) {
        m->drawn = 1;
        S.drawn_images++;
        if (m->on_time) S.ready_first++; else S.late_first++;
    }
}

void tpack_forget(int id) {
    if (id < 0 || id >= g_nimg) return;
    S.gpu_bytes -= g_img[id].gpu_bytes;
    g_img[id].gpu_bytes = 0;
}

int tpack_evict(uint64_t frame) {
    if (S.gpu_bytes <= g_gpu_budget) return -1;
    int v = -1;
    for (int i = 0; i < g_nimg; i++)
        if (g_img[i].gpu_bytes && g_img[i].gpu_frame < frame && (v < 0 || g_img[i].gpu_frame < g_img[v].gpu_frame)) v = i;
    if (v < 0) return -1;
    S.gpu_bytes -= g_img[v].gpu_bytes;
    g_img[v].gpu_bytes = 0;
    S.evicted++;
    return v;
}

/* ---- start and end ---- */

static int has_ini(const char *dir) {
    char p[1200];
    struct stat st;
    snprintf(p, sizeof p, "%s/textures.ini", dir);
    return stat(p, &st) == 0;
}

static size_t env_mb(const char *name, size_t def) {
    const char *v = getenv(name);
    return v && atoi(v) > 0 ? (size_t)atoi(v) << 20 : def;
}

int tpack_init(const char *game_dir, int enabled) {
    char cand[4][1100];
    int nc = 0;
    const char *env = getenv("PSP2I_TEXTURE_PACK_DIR");
    if (env && env[0]) snprintf(cand[nc++], sizeof cand[0], "%s", env);
    snprintf(cand[nc++], sizeof cand[0], "%s/TEXTURES/" GAME_ID, game_dir);
    snprintf(cand[nc++], sizeof cand[0], "%s/memstick/PSP/TEXTURES/" GAME_ID, game_dir);
    psp_io_host_path("ms0:/PSP/TEXTURES/" GAME_ID, cand[nc++], sizeof cand[0]);
    const char *dir = NULL;
    for (int i = 0; i < nc && !dir; i++) if (has_ini(cand[i])) dir = cand[i];
    if (!dir) { gamelog_note("texture pack: no texture pack (no textures.ini in %s, %s or %s)", cand[nc - 3], cand[nc - 2], cand[nc - 1]); return 0; }
    if (!enabled) { gamelog_note("texture pack: %s: switched off (Plus1.ini texture_pack=off)", dir); return 0; }
    const uint64_t t0 = now_us();
    if (tpack_load_dir(dir) < 0) { gamelog_note("texture pack: %s: cannot read textures.ini", dir); return 0; }
    int present = 0, present_entries = 0;
    for (int i = 0; i < g_nimg; i++) present += g_img[i].present;
    for (int i = 0; i < g_nent; i++) present_entries += g_ent[i].image >= 0 && g_img[g_ent[i].image].present;
    gamelog_note("texture pack: %s: %d entries (%d with a short key), %d images, %d of them present (%d entries); hash %s%s%s; "
                 "%d lines skipped, %d mip-level entries left out, %d other sections; read in %.1f ms",
                 dir, g_nent, g_short_keys, g_nimg, present, present_entries,
                 g_hash == HASH_XXH64 ? "xxh64" : g_hash == HASH_XXH32 ? "xxh32" : "quick (not supported: nothing will match)",
                 g_ignore_addr ? ", ignoreAddress" : "", g_reduce ? ", reduceHash" : "",
                 g_bad_lines, g_mip_entries, g_other_sections, (now_us() - t0) / 1000.0);
    if (g_hash == HASH_QUICK) return 0;
    g_cpu_budget = env_mb("PSP2I_TEXTURE_PACK_CPU_MB", g_cpu_budget);
    g_gpu_budget = env_mb("PSP2I_TEXTURE_PACK_GPU_MB", g_gpu_budget);
    if (getenv("PSP2I_TEXTURE_PACK_WAIT_US")) g_wait_us = (unsigned)atoi(getenv("PSP2I_TEXTURE_PACK_WAIT_US"));
    g_upload_budget = env_mb("PSP2I_TEXTURE_PACK_UPLOAD_MB", g_upload_budget);
    if (getenv("PSP2I_TEXTURE_PACK_PROBE")) {
        char p[1200];
        snprintf(p, sizeof p, "%s/logs/texture_pack_probe.txt", game_dir);
        snprintf(g_probe_base, sizeof g_probe_base, "%s/logs/texture_pack_probe", game_dir);
        g_probe = fopen(p, "w");
    }
    start_threads();
    g_on = 1;
    return 1;
}

void tpack_shutdown(void) {
    if (!g_on) return;
    LOCK(&g_lock);
    g_quit = 1;
    COND_WAKE(&g_cond);
    UNLOCK(&g_lock);
    int replaced_entries = 0;
    for (int i = 0; i < g_nent; i++) replaced_entries += g_ent[i].image >= 0;
    gamelog_note("texture pack: at exit: %d textures drawn from the pack (images; the pack names %d, %d entries); "
                 "%llu textures hashed, %llu found in the pack, %llu left as they are (the pack lists several palettes for their data); "
                 "%llu images wanted, %llu loaded (%.0f MB, %.0f ms decoding; %llu of them no larger than the game's, smoothed to 4x), "
                 "%llu failed, %llu not in the pack folder (the game's own texture drawn); "
                 "ready by their first frame %llu, later %llu (%llu waits, %.1f ms); %llu uploads (%.0f MB), %llu released; "
                 "peak decoded %.0f MB, peak on the GPU %.0f MB",
                 S.drawn_images, g_nimg, replaced_entries, (unsigned long long)S.lookups, (unsigned long long)S.matched,
                 (unsigned long long)S.ambiguous, (unsigned long long)S.wanted_images, (unsigned long long)S.loaded,
                 S.bytes_loaded / 1048576.0, S.decode_us / 1000.0, (unsigned long long)S.smoothed, (unsigned long long)S.failed, (unsigned long long)S.missing_wanted,
                 (unsigned long long)S.ready_first, (unsigned long long)S.late_first, (unsigned long long)S.waits, S.waited_us / 1000.0,
                 (unsigned long long)S.uploads, S.upload_bytes / 1048576.0, (unsigned long long)S.evicted,
                 S.cpu_peak / 1048576.0, S.gpu_peak / 1048576.0);
    if (g_probe) { fclose(g_probe); g_probe = NULL; }
    g_on = 0;
}
