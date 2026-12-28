/* English voices in the game (voices.h): english_voices/ next to the exe, laid out as the disc,
 * is handed to the runtime as the disc overlay (psp_io_set_disc_overlay), so the game opens
 * its movies instead of the disc's; and each ATRAC clip the game opens is looked up in the clip
 * table (voices_clips.h: its size, the SHA-1 of its first 4 KB) and, when it is one of the 108
 * the US release voiced in English, english_voices/clips/<us>.at3 plays instead
 * (psp_atrac_set_substitute). Nothing on the disc changes: deleting the folder, or
 * english_voices=off in Plus1.ini (the settings menu's AUDIO > ENGLISH VOICES, at
 * once: voices_set), brings the Japanese voices back. The folder is made by voices_make
 * (voices_make.c). PSP2I_CLIP_LOG=1: a game_log line for every clip the game opens. */
#include "voices.h"
#include "discs.h"
#include "gamelog.h"

#include <psprecomp/hle.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define is_dir(m) (((m) & _S_IFDIR) != 0)
#else
#define is_dir(m) S_ISDIR(m)
#endif

static char g_dir[1100];          /* english_voices/, as voices_init found it ("" = not there) */
static volatile int g_on;         /* English voices in use (the clips follow at once) */
static int g_clip_log;            /* PSP2I_CLIP_LOG */
static const uint8_t **g_clip;    /* per table entry: the loaded clip, or NULL */
static uint8_t *g_clip_bad;       /* per table entry: missing or not the known file (said once) */

int voices_present(void) { return g_dir[0] != 0; }

static int all_zero(const uint8_t *p, int n) {
    for (int i = 0; i < n; i++) if (p[i]) return 0;
    return 1;
}

static void hex8(char out[17], const uint8_t *h) {
    for (int i = 0; i < 8; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
}

/* english_voices/clips/<us>.at3 for table entry `i`, loaded once (kept for the game's life:
 * the runtime decodes from it), or NULL. */
static const uint8_t *clip_data(const voices_clip *c, int i) {
    if (g_clip[i] || g_clip_bad[i]) return g_clip[i];
    char path[1200];
    snprintf(path, sizeof path, "%s/clips/%d.at3", g_dir, c->us);
    FILE *f = fopen(path, "rb");
    uint8_t *d = (uint8_t *)malloc(c->us_size + 1);
    size_t got = f && d ? fread(d, 1, c->us_size + 1, f) : 0;
    if (f) fclose(f);
    uint8_t h[20];
    if (got == c->us_size) disc_sha1_mem(d, got, h);
    if (got != c->us_size || memcmp(h, c->us_sha1, 20) != 0) {
        free(d);
        g_clip_bad[i] = 1;
        gamelog_note("voices: %s is %s; that clip keeps its Japanese voice (run the setup again with the US disc)",
                     path, f ? "not the known file" : "missing");
        return NULL;
    }
    g_clip[i] = d;
    return d;
}

/* SHA-1 of the 0x40 disc bytes before where the game read `addr` from (psp_io_disc_source): 1, or
 * 0 if it was not read from the disc image. */
static int disc_pre(uint32_t addr, int64_t *src, uint8_t h[20]) {
    uint8_t pre[0x40];
    *src = psp_io_disc_source(addr);
    if (*src < 0x40 || psp_io_disc_read(*src - 0x40, pre, sizeof pre) != 0) return 0;
    disc_sha1_mem(pre, sizeof pre, h);
    return 1;
}

/* psp_atrac_substitute_fn: the English clip for a clip the game opens, or NULL. One Japanese clip
 * stands for two English ones (two shops share it): the 0x40 disc bytes before where the game
 * read it from (its header in that shop's package) tell them apart (jp_pre). */
static const uint8_t *substitute(const uint8_t *head, uint32_t n, uint32_t file_size, uint32_t addr, uint32_t *size) {
    if (!g_on || !g_clip) return NULL;
    int count;
    const voices_clip *c = voices_clips(&count);
    int lo = 0, hi = count;                                   /* the first entry of this size */
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (c[mid].jp_size < file_size) lo = mid + 1;
        else hi = mid;
    }
    uint8_t key[20], ph[20];
    int have_key = 0, have_ph = 0, pick = -1, first = -1;
    int64_t src = -1;
    for (int i = lo; i < count && c[i].jp_size == file_size; i++) {
        if (!have_key) { disc_sha1_mem(head, n, key); have_key = 1; }
        if (memcmp(c[i].jp_key, key, 20) != 0) continue;
        if (first < 0) first = i;
        if (all_zero(c[i].jp_pre, 20)) { pick = i; break; }
        if (!have_ph) have_ph = disc_pre(addr, &src, ph) ? 1 : -1;
        if (have_ph > 0 && !memcmp(c[i].jp_pre, ph, 20)) { pick = i; break; }
    }
    const int told = pick >= 0;
    if (pick < 0) pick = first;                               /* one clip, two shops: not told apart */
    if (g_clip_log) {
        char k[17] = "-", q[17] = "-";
        if (!have_key) { disc_sha1_mem(head, n, key); have_key = 1; }
        hex8(k, key);
        if (!have_ph) have_ph = disc_pre(addr, &src, ph) ? 1 : -1;
        if (have_ph > 0) hex8(q, ph);
        if (pick < 0) gamelog_note("voices: clip %u bytes from disc byte %lld, key %s, before %s: not one of the English clips",
                                   file_size, (long long)src, k, q);
        else gamelog_note("voices: clip %u bytes from disc byte %lld, key %s, before %s: English clip %d%s", file_size,
                          (long long)src, k, q, c[pick].us, told ? "" : " (its shop not told apart: the first)");
    }
    if (pick < 0) return NULL;
    const uint8_t *d = clip_data(&c[pick], pick);
    if (d) *size = c[pick].us_size;
    return d;
}

int voices_set(int on) {
    g_on = on && g_dir[0];
    psp_io_set_disc_overlay(on && g_dir[0] ? g_dir : "");
    fprintf(stderr, "voices: %s\n", !g_dir[0] ? "no english_voices folder" : on ? "English voices on" : "English voices off (Japanese)");
    return on && g_dir[0];
}

int voices_init(const char *game_dir, int on) {
    char dir[1100], movies[1200];
    snprintf(dir, sizeof dir, "%s/english_voices", game_dir && game_dir[0] ? game_dir : ".");
    struct stat st;
    g_dir[0] = 0;
    g_on = 0;
    {
        const char *e = getenv("PSP2I_CLIP_LOG");
        g_clip_log = e && e[0] && e[0] != '0';
    }
    if (stat(dir, &st) != 0 || !is_dir(st.st_mode)) {
        psp_io_set_disc_overlay("");
        return 0;
    }
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    {
        int count;
        voices_clips(&count);
        g_clip = (const uint8_t **)calloc((size_t)count, sizeof *g_clip);
        g_clip_bad = (uint8_t *)calloc((size_t)count, 1);
        if (g_clip && g_clip_bad) psp_atrac_set_substitute(substitute);
    }
    if (!on) {
        psp_io_set_disc_overlay("");
        fprintf(stderr, "voices: %s is there but english_voices=off (Plus1.ini): Japanese voices\n", dir);
        return 0;
    }
    psp_io_set_disc_overlay(dir);
    g_on = 1;
    char clips[1200];
    snprintf(movies, sizeof movies, "%s/PSP_GAME/USRDIR/Movie", dir);
    snprintf(clips, sizeof clips, "%s/clips", dir);
    const int have_movies = stat(movies, &st) == 0 && is_dir(st.st_mode);
    const int have_clips = stat(clips, &st) == 0 && is_dir(st.st_mode);
    fprintf(stderr, "voices: English voices from %s (%s, %s)\n", dir, have_movies ? "movies" : "no movies",
            have_clips ? "clips" : "no clips: run the setup again with the US disc for them");
    return 1;
}
