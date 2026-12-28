/* The Internet lobby's two big screens: the server owner's pictures, made into the GIM picture the
 * game shows on them (docs/server-admin.md).
 *
 * The folder `<data>/lobby_screens/` holds ordinary pictures (PNG, JPEG, BMP, GIF, TGA); its
 * `left/` and `right/` folders hold one screen's own. A screen with no picture of its own shows the
 * folder's; with none there either, the other screen's. The first picture by name that loads is
 * used. Each is fitted to 2:1 (256 x 128) with black bars and reduced to 127 colours plus a
 * transparent one (transparent pixels show the game's own board behind).
 *
 * The answer is one 256 x 256 GIM, 8-bit indexed, swizzled (the game's texture mode), its 256
 * colour palette after it: rows 0-127 and palette 0-127 the right screen (the first the game draws),
 * rows 128-255 and palette 128-255 the left. The game client moves each screen's v into its half.
 * No picture at all: an empty item, and the client answers the game with its transparent picture.
 *
 * GIM is the PSP's documented picture format; this encoder is our own.
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#endif

#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_ONLY_TGA
#define STBI_MAX_DIMENSIONS 16384
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define FILE_MAX    (64u * 1024u * 1024u)   /* a picture file bigger than this is skipped */
#define PIXELS_MAX  (40u * 1024u * 1024u)   /* and one of more pixels than this */
#define NAMES_MAX   256                     /* pictures looked at in one folder */

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

/* ---- the GIM ---------------------------------------------------------------------------- */

/* A block's header: type, its size (to the next sibling), its first child (16 for a container,
 * its own size for a leaf), its data (16). */
static void gim_block(uint8_t *p, int type, uint32_t size, uint32_t child) {
    put16(p, (uint32_t)type);
    put16(p + 2, 0);
    put32(p + 4, size);
    put32(p + 8, child);
    put32(p + 12, 16);
}

/* A picture's or palette's 0x40-byte header: format, pixel order, size, bits a pixel, one level,
 * one frame; the pixels follow at +0x40. */
static void gim_info(uint8_t *p, int format, int order, int w, int h, int bpp, uint32_t bytes) {
    put16(p + 0x00, 0x30);
    put16(p + 0x04, (uint32_t)format);
    put16(p + 0x06, (uint32_t)order);
    put16(p + 0x08, (uint32_t)w);
    put16(p + 0x0A, (uint32_t)h);
    put16(p + 0x0C, (uint32_t)bpp);
    put16(p + 0x0E, 16);
    put16(p + 0x10, 1);
    put16(p + 0x12, 2);
    put32(p + 0x18, 0x30);
    put32(p + 0x1C, 0x40);
    put32(p + 0x20, 0x40 + bytes);
    put16(p + 0x28, 1);
    put16(p + 0x2A, 1);
    put16(p + 0x2C, 3);
    put16(p + 0x2E, 1);
    put32(p + 0x30, 0x40);
}

uint8_t *gim_index8(const uint8_t *idx, int w, int h, const uint32_t pal[256], int swizzle, uint32_t *len) {
    if (w <= 0 || h <= 0 || (swizzle && (w % 16 || h % 8))) return NULL;
    const uint32_t pix = (uint32_t)w * (uint32_t)h, plt = 256 * 4;
    const uint32_t img = 16 + 0x40 + pix, pal_b = 16 + 0x40 + plt;
    const uint32_t total = 16 + 16 + 16 + img + pal_b;
    uint8_t *g = (uint8_t *)calloc(1, total);
    if (!g) return NULL;
    memcpy(g, "MIG.00.1PSP", 12);
    gim_block(g + 0x10, 0x02, total - 0x10, 16);           /* the file */
    gim_block(g + 0x20, 0x03, total - 0x20, 16);           /* the picture */
    gim_block(g + 0x30, 0x04, img, img);                   /* its pixels */
    gim_info(g + 0x40, 0x05, swizzle ? 1 : 0, w, h, 8, pix);
    uint8_t *d = g + 0x40 + 0x40;
    if (!swizzle) memcpy(d, idx, pix);
    else                                                   /* 16 bytes x 8 rows a block */
        for (int by = 0; by < h; by += 8)
            for (int bx = 0; bx < w; bx += 16)
                for (int y = 0; y < 8; y++, d += 16) memcpy(d, idx + (size_t)(by + y) * (size_t)w + (size_t)bx, 16);
    uint8_t *p = g + 0x30 + img;                           /* the palette, R G B A a colour */
    gim_block(p, 0x05, pal_b, pal_b);
    gim_info(p + 16, 0x03, 0, 256, 1, 32, plt);
    for (int i = 0; i < 256; i++) put32(p + 16 + 0x40 + 4 * i, pal[i]);
    *len = total;
    return g;
}

/* ---- one picture to one screen's frame ---------------------------------------------------- */

static uint8_t *read_file(const char *path, uint32_t *n, char *why, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(why, cap, "it cannot be opened"); return NULL; }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || (unsigned long)size > FILE_MAX) {
        fclose(f);
        snprintf(why, cap, size <= 0 ? "it is empty" : "it is bigger than %u MB", FILE_MAX >> 20);
        return NULL;
    }
    uint8_t *b = (uint8_t *)malloc((size_t)size);
    const size_t got = b ? fread(b, 1, (size_t)size, f) : 0;
    fclose(f);
    if (!b || got != (size_t)size) { free(b); snprintf(why, cap, "it cannot be read"); return NULL; }
    *n = (uint32_t)size;
    return b;
}

/* Fit w x h RGBA into the frame (SCREENS_W x SCREENS_H) at its own shape, black bars around. */
static void fit(const uint8_t *src, int w, int h, uint8_t *out) {
    for (int i = 0; i < SCREENS_W * SCREENS_H; i++) { out[4 * i] = out[4 * i + 1] = out[4 * i + 2] = 0; out[4 * i + 3] = 255; }
    const double sx = (double)SCREENS_W / w, sy = (double)SCREENS_H / h, sc = sx < sy ? sx : sy;
    int dw = (int)(w * sc + 0.5), dh = (int)(h * sc + 0.5);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dw > SCREENS_W) dw = SCREENS_W;
    if (dh > SCREENS_H) dh = SCREENS_H;
    const int ox = (SCREENS_W - dw) / 2, oy = (SCREENS_H - dh) / 2;
    const double fx = (double)w / dw, fy = (double)h / dh;
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            double acc[4] = { 0, 0, 0, 0 }, wsum = 0;
            if (fx <= 1.0 && fy <= 1.0) {                  /* bigger: bilinear */
                double u = (x + 0.5) * fx - 0.5, v = (y + 0.5) * fy - 0.5;
                if (u < 0) u = 0;
                if (v < 0) v = 0;
                int x0 = (int)u, y0 = (int)v;
                int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
                const double ax = u - x0, ay = v - y0;
                const int xs[2] = { x0, x1 }, ys[2] = { y0, y1 };
                const double wx[2] = { 1 - ax, ax }, wy[2] = { 1 - ay, ay };
                for (int j = 0; j < 2; j++)
                    for (int i = 0; i < 2; i++) {
                        const uint8_t *s = src + 4 * ((size_t)ys[j] * (size_t)w + (size_t)xs[i]);
                        const double k = wx[i] * wy[j], a = s[3] / 255.0;
                        acc[0] += s[0] * a * k; acc[1] += s[1] * a * k; acc[2] += s[2] * a * k; acc[3] += s[3] * k;
                        wsum += k;
                    }
            } else {                                       /* smaller: the average of the pixels covered */
                int x0 = (int)(x * fx), x1 = (int)((x + 1) * fx), y0 = (int)(y * fy), y1 = (int)((y + 1) * fy);
                if (x1 <= x0) x1 = x0 + 1;
                if (y1 <= y0) y1 = y0 + 1;
                if (x1 > w) x1 = w;
                if (y1 > h) y1 = h;
                for (int yy = y0; yy < y1; yy++)
                    for (int xx = x0; xx < x1; xx++) {
                        const uint8_t *s = src + 4 * ((size_t)yy * (size_t)w + (size_t)xx);
                        const double a = s[3] / 255.0;
                        acc[0] += s[0] * a; acc[1] += s[1] * a; acc[2] += s[2] * a; acc[3] += s[3];
                        wsum += 1;
                    }
            }
            uint8_t *d = out + 4 * ((size_t)(oy + y) * SCREENS_W + (size_t)(ox + x));
            const double alpha = wsum > 0 ? acc[3] / wsum : 0;
            if (alpha < 1) { d[0] = d[1] = d[2] = 0; d[3] = 0; continue; }
            for (int c = 0; c < 3; c++) {
                const double v = acc[c] / wsum / (alpha / 255.0);
                d[c] = (uint8_t)(v > 255 ? 255 : v + 0.5);
            }
            d[3] = (uint8_t)(alpha + 0.5);
        }
}

int screens_frame(const char *path, uint8_t *out, char *why, size_t cap) {
    uint32_t n = 0;
    uint8_t *file = read_file(path, &n, why, cap);
    if (!file) return -1;
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(file, (int)n, &w, &h, &comp)) {
        free(file);
        snprintf(why, cap, "it is not a picture this server reads (%s)", stbi_failure_reason());
        return -1;
    }
    if (w <= 0 || h <= 0 || (uint64_t)w * (uint64_t)h > PIXELS_MAX) {
        free(file);
        snprintf(why, cap, "it is too big (%d x %d)", w, h);
        return -1;
    }
    uint8_t *rgba = stbi_load_from_memory(file, (int)n, &w, &h, &comp, 4);
    free(file);
    if (!rgba) { snprintf(why, cap, "it is damaged (%s)", stbi_failure_reason()); return -1; }
    fit(rgba, w, h, out);
    stbi_image_free(rgba);
    return 0;
}

/* ---- 127 colours and a transparent one (median cut) --------------------------------------- */

typedef struct { int lo, hi; } box;   /* a range of the pixel list */

static uint32_t *g_sort_px;           /* qsort's context (one thread: the server's) */
static int g_sort_ch;
static int cmp_ch(const void *a, const void *b) {
    const int ka = (int)((*(const uint32_t *)a >> (8 * g_sort_ch)) & 0xFF), kb = (int)((*(const uint32_t *)b >> (8 * g_sort_ch)) & 0xFF);
    return ka - kb;
}

static void box_range(const uint32_t *px, box b, int lo[3], int hi[3]) {
    for (int c = 0; c < 3; c++) { lo[c] = 255; hi[c] = 0; }
    for (int i = b.lo; i < b.hi; i++)
        for (int c = 0; c < 3; c++) {
            const int v = (int)((px[i] >> (8 * c)) & 0xFF);
            if (v < lo[c]) lo[c] = v;
            if (v > hi[c]) hi[c] = v;
        }
}

/* frame: SCREENS_W x SCREENS_H RGBA. Writes the indices (base .. base + 127) and pal[base..]. */
void screens_quantize(const uint8_t *frame, uint8_t *idx, uint32_t *pal, int base) {
    const int n = SCREENS_W * SCREENS_H;
    uint32_t *px = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)n);
    int m = 0;
    for (int i = 0; i < n; i++)
        if (frame[4 * i + 3] >= 128) px[m++] = (uint32_t)frame[4 * i] | (uint32_t)frame[4 * i + 1] << 8 | (uint32_t)frame[4 * i + 2] << 16;
    box boxes[127];
    int nb = 0;
    if (m) boxes[nb++] = (box){ 0, m };
    g_sort_px = px;
    while (nb < 127) {                       /* split the box with the widest colour range */
        int best = -1, best_r = 0, best_c = 0;
        for (int k = 0; k < nb; k++) {
            if (boxes[k].hi - boxes[k].lo < 2) continue;
            int lo[3], hi[3];
            box_range(px, boxes[k], lo, hi);
            for (int c = 0; c < 3; c++)
                if (hi[c] - lo[c] > best_r) { best_r = hi[c] - lo[c]; best = k; best_c = c; }
        }
        if (best < 0) break;
        g_sort_ch = best_c;
        qsort(px + boxes[best].lo, (size_t)(boxes[best].hi - boxes[best].lo), sizeof(uint32_t), cmp_ch);
        const int mid = (boxes[best].lo + boxes[best].hi) / 2;
        boxes[nb++] = (box){ mid, boxes[best].hi };
        boxes[best].hi = mid;
    }
    pal[base] = 0;                           /* transparent */
    int pr[127], pg[127], pb[127];
    for (int k = 0; k < 127; k++) {
        if (k < nb) {
            double s[3] = { 0, 0, 0 };
            for (int i = boxes[k].lo; i < boxes[k].hi; i++)
                for (int c = 0; c < 3; c++) s[c] += (double)((px[i] >> (8 * c)) & 0xFF);
            const double cnt = (double)(boxes[k].hi - boxes[k].lo);
            pr[k] = (int)(s[0] / cnt + 0.5); pg[k] = (int)(s[1] / cnt + 0.5); pb[k] = (int)(s[2] / cnt + 0.5);
            pal[base + 1 + k] = (uint32_t)pr[k] | (uint32_t)pg[k] << 8 | (uint32_t)pb[k] << 16 | 0xFF000000u;
        } else pal[base + 1 + k] = 0xFF000000u;
    }
    free(px);
    /* Each pixel to its nearest colour; a 15-bit cache keeps it quick. */
    int16_t *cache = (int16_t *)malloc(sizeof(int16_t) * 32768);
    if (cache) for (int i = 0; i < 32768; i++) cache[i] = -1;
    for (int i = 0; i < n; i++) {
        const uint8_t *p = frame + 4 * i;
        if (p[3] < 128 || !nb) { idx[i] = (uint8_t)base; continue; }
        const int key = (p[0] >> 3) | (p[1] >> 3) << 5 | (p[2] >> 3) << 10;
        int k = cache ? cache[key] : -1;
        if (k < 0) {
            int bd = 1 << 30;
            k = 0;
            for (int j = 0; j < nb; j++) {
                const int dr = p[0] - pr[j], dg = p[1] - pg[j], db = p[2] - pb[j];
                const int d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
                if (d < bd) { bd = d; k = j; }
            }
            if (cache) cache[key] = (int16_t)k;
        }
        idx[i] = (uint8_t)(base + 1 + k);
    }
    free(cache);
}

/* ---- the folder ---------------------------------------------------------------------------- */

static int is_picture(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot || name[0] == '.') return 0;
    static const char *const EXT[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga" };
    for (size_t i = 0; i < sizeof EXT / sizeof EXT[0]; i++) {
        const char *e = EXT[i];
        size_t k = 0;
        while (e[k] && dot[k] && (dot[k] | 0x20) == e[k]) k++;
        if (!e[k] && !dot[k]) return 1;
    }
    return 0;
}

static char *dup_name(const char *s) {
    const size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

static int cmp_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* The pictures in one folder (not its subfolders), sorted by name; free with free_names. */
static int list_pictures(const char *dir, char **names, int cap) {
    int n = 0;
#ifdef _WIN32
    char pat[P2S_PATH_MAX + 40];
    snprintf(pat, sizeof pat, "%s/*", dir);
    struct _finddata_t fd;
    intptr_t h = _findfirst(pat, &fd);
    if (h == -1) return 0;
    do {
        if (!(fd.attrib & _A_SUBDIR) && is_picture(fd.name) && n < cap && (names[n] = dup_name(fd.name)) != NULL) n++;
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!is_picture(e->d_name) || n >= cap) continue;
        char p[P2S_PATH_MAX + 300];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && (names[n] = dup_name(e->d_name)) != NULL) n++;
    }
    closedir(d);
#endif
    qsort(names, (size_t)n, sizeof names[0], cmp_name);
    return n;
}

static void free_names(char **names, int n) { for (int i = 0; i < n; i++) free(names[i]); }

static uint32_t fnv(uint32_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

static const char *const SUB[3] = { "", "/right", "/left" };

uint32_t screens_signature(const char *dir) {
    uint32_t h = 2166136261u;
    for (int s = 0; s < 3; s++) {
        char d[P2S_PATH_MAX + 40], *names[NAMES_MAX];
        snprintf(d, sizeof d, "%s%s", dir, SUB[s]);
        const int n = list_pictures(d, names, NAMES_MAX);
        h = fnv(h, &s, sizeof s);
        for (int i = 0; i < n; i++) {
            char p[P2S_PATH_MAX + 300];
            snprintf(p, sizeof p, "%s/%s", d, names[i]);
            long long t[2] = { 0, 0 };
#ifdef _WIN32
            struct _stat64 st;
            if (_stat64(p, &st) == 0) { t[0] = (long long)st.st_mtime; t[1] = (long long)st.st_size; }
#else
            struct stat st;
            if (stat(p, &st) == 0) { t[0] = (long long)st.st_mtime; t[1] = (long long)st.st_size; }
#endif
            h = fnv(h, names[i], strlen(names[i]) + 1);
            h = fnv(h, t, sizeof t);
        }
        free_names(names, n);
    }
    return h;
}

/* The first picture in `sub` that loads, into frame; 1 found, 0 none. Broken ones are reported. */
static int first_picture(const char *dir, int sub, uint8_t *frame, char *used, size_t used_cap,
                         void (*warn)(void *ctx, const char *msg), void *ctx) {
    char d[P2S_PATH_MAX + 40], *names[NAMES_MAX];
    snprintf(d, sizeof d, "%s%s", dir, SUB[sub]);
    const int n = list_pictures(d, names, NAMES_MAX);
    int found = 0;
    for (int i = 0; i < n && !found; i++) {
        char p[P2S_PATH_MAX + 300], why[160];
        snprintf(p, sizeof p, "%s/%s", d, names[i]);
        if (screens_frame(p, frame, why, sizeof why) == 0) {
            found = 1;
            snprintf(used, used_cap, "%s%s%s", SUB[sub][0] ? SUB[sub] + 1 : "", SUB[sub][0] ? "/" : "", names[i]);
        } else if (warn) {
            char msg[P2S_PATH_MAX + 500];
            snprintf(msg, sizeof msg, "lobby screens: %s is skipped: %s", p, why);
            warn(ctx, msg);
        }
    }
    free_names(names, n);
    return found;
}

uint8_t *screens_gim(const char *dir, uint32_t *len, char *note, size_t note_cap,
                     void (*warn)(void *ctx, const char *msg), void *ctx) {
    const size_t fb = (size_t)SCREENS_W * SCREENS_H * 4;
    uint8_t *frame[3] = { (uint8_t *)malloc(fb), (uint8_t *)malloc(fb), (uint8_t *)malloc(fb) };  /* folder, right, left */
    char used[3][300] = { "", "", "" };
    int have[3] = { 0, 0, 0 };
    uint8_t *g = NULL;
    *len = 0;
    if (note && note_cap) note[0] = '\0';
    if (!frame[0] || !frame[1] || !frame[2]) goto done;
    for (int s = 0; s < 3; s++) have[s] = first_picture(dir, s, frame[s], used[s], sizeof used[s], warn, ctx);
    if (!have[0] && !have[1] && !have[2]) goto done;
    /* right: its own, the folder's, the left's; left: the same the other way */
    const int right = have[1] ? 1 : have[0] ? 0 : 2, left = have[2] ? 2 : have[0] ? 0 : 1;
    uint8_t *idx = (uint8_t *)malloc((size_t)SCREENS_W * SCREENS_H * 2);
    uint32_t pal[256];
    if (!idx) goto done;
    screens_quantize(frame[right], idx, pal, 0);
    screens_quantize(frame[left], idx + SCREENS_W * SCREENS_H, pal, 128);
    g = gim_index8(idx, SCREENS_W, SCREENS_H * 2, pal, 1, len);
    free(idx);
    if (note && note_cap) snprintf(note, note_cap, "right screen %s, left screen %s", used[right], used[left]);
done:
    for (int s = 0; s < 3; s++) free(frame[s]);
    return g;
}

/* ---- the server's side --------------------------------------------------------------------- */

static void warn_log(void *ctx, const char *msg) { slog((p2s_server *)ctx, 1, "%s", msg); }

void screens_check(p2s_server *s, int force) {
    char dir[P2S_PATH_MAX + 32];
    snprintf(dir, sizeof dir, "%s/lobby_screens", s->cfg.data_dir);
    const uint32_t sig = screens_signature(dir);
    if (!force && s->screens_loaded && sig == s->screens_sig) return;
    s->screens_sig = sig;
    s->screens_loaded = 1;
    char note[700];
    uint32_t len = 0;
    uint8_t *g = screens_gim(dir, &len, note, sizeof note, warn_log, s);
    const uint32_t before = s->screens.version;
    free(s->screens.data);
    s->screens.data = g;
    s->screens.len = g ? len : 0;
    s->screens.version = g ? po_fnv1a32(g, len) | 1u : 1u;
    if (s->screens.version == before) return;
    if (g) slog(s, 0, "lobby screens: %s (%u bytes)", note, len);
    else slog(s, before ? 0 : 2, "lobby screens: no pictures in %s: the game's own board shows", dir);
    if (before) screens_announce(s);
}
