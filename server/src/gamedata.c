/* Reading the game's archives from a PSP2i disc image (psp2i_gamedata.h).
 *
 * Found from the disc's file list and the game's generated code, 2026-12-17:
 *
 *   PSP_GAME/USRDIR/file.fpb   the main archive (also PSP_GAME/USRDIR/boost.fpb, the data loaded
 *                              at the start, and PSP_GAME/INSDIR/MEDIA.FPB). +0: 8192 u16 hash buckets; +0x4004: u32 n; +0x4010:
 *                              n entries of {u32 name hash, u32 offset}, sorted by offset; the
 *                              last one marks the end. An offset with bit 31 set is in
 *                              PSP_GAME/INSDIR/MEDIA.FPB (offset & 0x7FFFFFFF) instead. A file's
 *                              size is the distance to the next entry in the same archive.
 *   a file                     either stored as it is, or an "NMLL" container:
 *                                +4 u16 flags (0x1000: only the start is encrypted), +8 u32 header
 *                                size, +12 u32 count, +16 u32 size, +20 u32 packed size (0: not
 *                                packed), +24 u32 pointer-table size, +28 u32 key (0: plain),
 *                                +48 the type ("REL", "UNT", "STD", ...).
 *                              From +0x40, a record of 0x60 bytes per file in it: a name (32
 *                              bytes), u32 offset, size, pointer-table offset, size (these 0x30
 *                              bytes encrypted), then hashes.
 *                              The payload starts at the header size rounded up to 2048 bytes
 *                              (flag 0x1000: to 64 bytes). Encrypted: the game's loader (0x08D56C34) keys its cipher with the 4
 *                              key bytes (0x08D65FEC); with flag 0x1000 only the first
 *                              min(n, ((n ^ (n >> 11)) & 0xE0) + 32) bytes are (0x08D5752C), n
 *                              being the stored length. Then it unpacks (packed size != 0): with
 *                              flag 0x1000 raw deflate (0x08D5DE64 -> 0x08DE0C40), else the LZ77
 *                              below (0x08D5DDC8).
 *   the cipher                 Blowfish (the tables are the digits of pi, computed below) whose
 *                              round function indexes S0 with the LOW byte (0x08D65234): F(x) =
 *                              ((S0[x & 255] + S1[x >> 8 & 255]) ^ S2[x >> 16 & 255]) + S3[x >> 24];
 *                              key bytes and blocks are little-endian words; only whole 8-byte
 *                              blocks are encrypted.
 *   the packing                LZ77 with flag bits taken low bit first from flag bytes read when
 *                              needed: 1 = a literal byte; 01 = a long copy (u16 w: w == 0 ends;
 *                              offset (w >> 3) - 8192; length w & 7 + 2, or when 0 the next byte
 *                              + 1); 00 = a short copy (two more bits b1 b0: length b + 2; then
 *                              one byte, offset byte - 256).
 *
 * MIT License (see LICENSE at the repository root).
 */
#include "psp2i_gamedata.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <strings.h>
#endif

/* stb_image's inflate (public domain, vendored for the game in port/third_party/stb). */
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_ONLY_PNG
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#ifdef _WIN32
#define fseek64 _fseeki64
#else
#define fseek64 fseeko
#endif

static void say(char *err, size_t cap, const char *fmt, ...) {
    if (!err || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

/* ---- The digits of pi (Blowfish's initial tables), by Machin's formula on 32-bit words. ---- */

#define PI_WORDS (18 + 1024)
#define PI_PREC (PI_WORDS + 4)              /* fraction words kept, a few spare for rounding */

/* acc += sign * arctan(1/x), fixed point with PI_PREC fraction words (index 0 = integer part). */
static void arctan_add(uint32_t *acc, uint32_t x, int sign, uint32_t *t, uint32_t *q) {
    const int n = PI_PREC + 1;
    memset(t, 0, sizeof(uint32_t) * (size_t)n);
    t[0] = 1;
    /* t = 1/x */
    uint64_t r = 0;
    for (int i = 0; i < n; i++) { const uint64_t v = (r << 32) | t[i]; t[i] = (uint32_t)(v / x); r = v % x; }
    const uint64_t x2 = (uint64_t)x * x;
    for (uint32_t k = 1;; k += 2) {
        /* q = t / k, add or subtract it */
        int zero = 1;
        r = 0;
        for (int i = 0; i < n; i++) { const uint64_t v = (r << 32) | t[i]; q[i] = (uint32_t)(v / k); r = v % k; if (q[i]) zero = 0; }
        if (zero) break;
        const int s = (((k - 1) / 2) & 1) ? -sign : sign;
        if (s > 0) {
            uint64_t c = 0;
            for (int i = n - 1; i >= 0; i--) { c += (uint64_t)acc[i] + q[i]; acc[i] = (uint32_t)c; c >>= 32; }
        } else {
            int64_t b = 0;
            for (int i = n - 1; i >= 0; i--) {
                int64_t v = (int64_t)acc[i] - q[i] + b;
                b = v < 0 ? -1 : 0;
                acc[i] = (uint32_t)(v + (v < 0 ? ((int64_t)1 << 32) : 0));
            }
        }
        /* t /= x^2 */
        r = 0;
        for (int i = 0; i < n; i++) { const uint64_t v = (r << 32) | t[i]; t[i] = (uint32_t)(v / x2); r = v % x2; }
    }
}

static uint32_t g_pi[PI_WORDS];
static int g_pi_done;

static void pi_words(void) {
    if (g_pi_done) return;
    const int n = PI_PREC + 1;
    uint32_t *acc = calloc((size_t)n * 3, sizeof(uint32_t));
    if (!acc) return;
    uint32_t *t = acc + n, *q = acc + 2 * n;
    /* pi = 16 atan(1/5) - 4 atan(1/239) */
    uint32_t *a5 = calloc((size_t)n, sizeof(uint32_t)), *a239 = calloc((size_t)n, sizeof(uint32_t));
    if (!a5 || !a239) { free(acc); free(a5); free(a239); return; }
    arctan_add(a5, 5, 1, t, q);
    arctan_add(a239, 239, 1, t, q);
    /* acc = 16*a5 - 4*a239 */
    uint64_t c = 0;
    for (int i = n - 1; i >= 0; i--) { c += (uint64_t)a5[i] * 16u; acc[i] = (uint32_t)c; c >>= 32; }
    uint32_t *m4 = a5;   /* reuse: m4 = 4*a239 */
    c = 0;
    for (int i = n - 1; i >= 0; i--) { c += (uint64_t)a239[i] * 4u; m4[i] = (uint32_t)c; c >>= 32; }
    int64_t b = 0;
    for (int i = n - 1; i >= 0; i--) {
        int64_t v = (int64_t)acc[i] - m4[i] + b;
        b = v < 0 ? -1 : 0;
        acc[i] = (uint32_t)(v + (v < 0 ? ((int64_t)1 << 32) : 0));
    }
    for (int i = 0; i < PI_WORDS; i++) g_pi[i] = acc[1 + i];   /* the fraction's words */
    free(acc); free(a5); free(a239);
    g_pi_done = 1;
}

/* ---- The cipher ---- */

static uint32_t F(const p2g_cipher *c, uint32_t x) {
    return ((c->s[0][x & 255] + c->s[1][(x >> 8) & 255]) ^ c->s[2][(x >> 16) & 255]) + c->s[3][x >> 24];
}

static void enc_block(const p2g_cipher *c, uint32_t *pl, uint32_t *pr) {
    uint32_t l = *pl, r = *pr;
    for (int i = 0; i < 16; i++) { l ^= c->p[i]; r ^= F(c, l); const uint32_t t = l; l = r; r = t; }
    const uint32_t t = l; l = r; r = t;
    r ^= c->p[16]; l ^= c->p[17];
    *pl = l; *pr = r;
}

static void dec_block(const p2g_cipher *c, uint32_t *pl, uint32_t *pr) {
    uint32_t l = *pl, r = *pr;
    for (int i = 17; i > 1; i--) { l ^= c->p[i]; r ^= F(c, l); const uint32_t t = l; l = r; r = t; }
    const uint32_t t = l; l = r; r = t;
    r ^= c->p[1]; l ^= c->p[0];
    *pl = l; *pr = r;
}

void p2g_cipher_init(p2g_cipher *c, const uint8_t *key, size_t keylen) {
    pi_words();
    memcpy(c->p, g_pi, sizeof c->p);
    memcpy(c->s, g_pi + 18, sizeof c->s);
    if (!keylen) return;   /* the bare tables (the tests look at them) */
    size_t j = 0;
    for (int i = 0; i < 18 && keylen; i++) {
        uint32_t w = 0;
        for (int k = 0; k < 4; k++) { w |= (uint32_t)key[j] << (8 * k); j = (j + 1) % keylen; }
        c->p[i] ^= w;
    }
    uint32_t l = 0, r = 0;
    for (int i = 0; i < 18; i += 2) { enc_block(c, &l, &r); c->p[i] = l; c->p[i + 1] = r; }
    for (int b = 0; b < 4; b++)
        for (int i = 0; i < 256; i += 2) { enc_block(c, &l, &r); c->s[b][i] = l; c->s[b][i + 1] = r; }
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

void p2g_cipher_decrypt(const p2g_cipher *c, uint8_t *buf, size_t len) {
    for (size_t i = 0; i + 8 <= len; i += 8) {
        uint32_t l = rd32(buf + i), r = rd32(buf + i + 4);
        dec_block(c, &l, &r);
        wr32(buf + i, l); wr32(buf + i + 4, r);
    }
}

void p2g_cipher_encrypt(const p2g_cipher *c, uint8_t *buf, size_t len) {
    for (size_t i = 0; i + 8 <= len; i += 8) {
        uint32_t l = rd32(buf + i), r = rd32(buf + i + 4);
        enc_block(c, &l, &r);
        wr32(buf + i, l); wr32(buf + i + 4, r);
    }
}

/* ---- The packing ---- */

long p2g_lz_decode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    size_t i = 0, o = 0;
    unsigned flags = 0, nb = 0;
#define BIT(out) do { if (!nb) { if (i >= n) return -1; flags = src[i++]; nb = 8; } (out) = flags & 1u; flags >>= 1; nb--; } while (0)
    while (o < cap) {
        unsigned b;
        BIT(b);
        if (b) { if (i >= n) return -1; dst[o++] = src[i++]; continue; }
        BIT(b);
        size_t len;
        long off;
        if (b) {
            if (i + 2 > n) return -1;
            const unsigned w = src[i] | (unsigned)src[i + 1] << 8;
            i += 2;
            if (!w) break;
            off = (long)(w >> 3) - 8192;
            len = w & 7u;
            if (!len) { if (i >= n) return -1; len = (size_t)src[i++] + 1; }
            else len += 2;
        } else {
            unsigned b1, b0;
            BIT(b1);
            BIT(b0);
            len = (b1 << 1 | b0) + 2;
            if (i >= n) return -1;
            off = (long)src[i++] - 256;
        }
        if ((long)o + off < 0) return -1;
        size_t from = (size_t)((long)o + off);
        for (size_t k = 0; k < len && o < cap; k++) dst[o++] = dst[from + k];
    }
#undef BIT
    return (long)o;
}

/* ---- The disc ---- */

struct p2g_disc {
    FILE *f;
    int64_t fpb, media, boost;   /* byte offsets in the image (0 = none) */
    uint32_t fpb_size, media_size, boost_size;
    int n, cap;                  /* containers found */
    int64_t *at;                 /* each one's place in the image */
    uint32_t *room;              /* bytes from there to the archive's end */
};

/* ISO 9660: a file's offset and size by its path (directories separated by '/', any case). */
static int iso_find(FILE *f, const char *path, int64_t *at, uint32_t *size) {
    uint8_t pvd[2048];
    if (fseek64(f, 16 * 2048, SEEK_SET) || fread(pvd, 1, 2048, f) != 2048) return -1;
    if (pvd[0] != 1 || memcmp(pvd + 1, "CD001", 5)) return -1;
    uint32_t lba = rd32(pvd + 156 + 2), len = rd32(pvd + 156 + 10);
    const char *p = path;
    for (;;) {
        const char *slash = strchr(p, '/');
        const size_t plen = slash ? (size_t)(slash - p) : strlen(p);
        if (len > (1u << 22)) return -1;
        uint8_t *dir = malloc(len);
        if (!dir) return -1;
        if (fseek64(f, (int64_t)lba * 2048, SEEK_SET) || fread(dir, 1, len, f) != len) { free(dir); return -1; }
        int found = 0;
        for (uint32_t i = 0; i < len;) {
            const uint8_t rl = dir[i];
            if (!rl) { i = (i / 2048 + 1) * 2048; continue; }
            if (i + 33 > len || i + rl > len) break;
            const uint8_t nl = dir[i + 32];
            const char *name = (const char *)dir + i + 33;
            size_t ml = nl;
            for (size_t k = 0; k < nl; k++) if (name[k] == ';') { ml = k; break; }
            if (ml == plen && nl > 0 && i + 33 + nl <= len) {
                size_t k = 0;
                for (; k < plen; k++) {
                    char a = name[k], b = p[k];
                    if (a >= 'a' && a <= 'z') a -= 32;
                    if (b >= 'a' && b <= 'z') b -= 32;
                    if (a != b) break;
                }
                if (k == plen) { lba = rd32(dir + i + 2); len = rd32(dir + i + 10); found = 1; break; }
            }
            i += rl;
        }
        free(dir);
        if (!found) return -1;
        if (!slash) { *at = (int64_t)lba * 2048; *size = len; return 0; }
        p = slash + 1;
    }
}

static int rd_at(FILE *f, int64_t at, void *buf, size_t n) {
    return fseek64(f, at, SEEK_SET) == 0 && fread(buf, 1, n, f) == n ? 0 : -1;
}

/* The containers: an "NMLL" at a 16-byte boundary of an archive (packed ones lie back to back). */
static int scan(p2g_disc *d, int64_t base, uint32_t size) {
    enum { CHUNK = 1 << 20 };
    uint8_t *buf = malloc(CHUNK);
    if (!buf) return -1;
    for (uint32_t pos = 0; pos < size; pos += CHUNK) {
        const uint32_t n = size - pos < CHUNK ? size - pos : CHUNK;
        if (rd_at(d->f, base + pos, buf, n)) { free(buf); return -1; }
        for (uint32_t i = 0; i + 64 <= n; i += 16) {
            if (memcmp(buf + i, "NMLL", 4)) continue;
            if (d->n == d->cap) {
                const int nc = d->cap ? d->cap * 2 : 4096;
                int64_t *at = realloc(d->at, sizeof *at * (size_t)nc);
                if (!at) { free(buf); return -1; }
                d->at = at;
                uint32_t *room = realloc(d->room, sizeof *room * (size_t)nc);
                if (!room) { free(buf); return -1; }
                d->room = room;
                d->cap = nc;
            }
            d->at[d->n] = base + pos + i;
            d->room[d->n] = size - (pos + i);
            d->n++;
        }
    }
    free(buf);
    return 0;
}

p2g_disc *p2g_open(const char *iso_path, char *err, size_t cap) {
    FILE *f = fopen(iso_path, "rb");
    if (!f) { say(err, cap, "cannot open %s", iso_path); return NULL; }
    p2g_disc *d = calloc(1, sizeof *d);
    if (!d) { fclose(f); say(err, cap, "out of memory"); return NULL; }
    d->f = f;
    if (iso_find(f, "PSP_GAME/USRDIR/file.fpb", &d->fpb, &d->fpb_size)) {
        say(err, cap, "%s: not a PSP2i disc image (no PSP_GAME/USRDIR/file.fpb)", iso_path);
        p2g_close(d);
        return NULL;
    }
    if (iso_find(f, "PSP_GAME/INSDIR/MEDIA.FPB", &d->media, &d->media_size)) d->media = 0, d->media_size = 0;
    if (iso_find(f, "PSP_GAME/USRDIR/boost.fpb", &d->boost, &d->boost_size)) d->boost = 0, d->boost_size = 0;
    if ((d->boost && scan(d, d->boost, d->boost_size)) || scan(d, d->fpb, d->fpb_size) || (d->media && scan(d, d->media, d->media_size))) {
        say(err, cap, "cannot read the archives");
        p2g_close(d);
        return NULL;
    }
    if (!d->n) { say(err, cap, "%s: no game files found in the archive", iso_path); p2g_close(d); return NULL; }
    return d;
}

void p2g_close(p2g_disc *d) {
    if (!d) return;
    if (d->f) fclose(d->f);
    free(d->at);
    free(d->room);
    free(d);
}

int p2g_count(const p2g_disc *d) { return d ? d->n : 0; }
int64_t p2g_offset(const p2g_disc *d, int index) { return d && index >= 0 && index < d->n ? d->at[index] : -1; }

#define MAX_FILE (64u << 20)

/* The size of the container at `h` (its first 64 bytes): header and stored payload. 0: not one. */
static uint64_t container_size(const uint8_t *h) {
    if (memcmp(h, "NMLL", 4)) return 0;
    const uint32_t flags = h[4] | (uint32_t)h[5] << 8, hs = rd32(h + 8), s1 = rd32(h + 16), s2 = rd32(h + 20);
    const uint32_t align = (flags & 0x1000u) ? 64u : 2048u;
    return (uint64_t)((hs + align - 1u) & ~(align - 1u)) + (s2 ? s2 : s1);
}

int p2g_unpack(const uint8_t *in, size_t avail, p2g_file *f, char *err, size_t cap) {
    memset(f, 0, sizeof *f);
    if (avail < 64 || memcmp(in, "NMLL", 4)) { say(err, cap, "not a container"); return -1; }
    const uint32_t flags = in[4] | (uint32_t)in[5] << 8, hs = rd32(in + 8), cnt = rd32(in + 12), s1 = rd32(in + 16), s2 = rd32(in + 20);
    const uint32_t key = rd32(in + 28), packed = (flags & 0x1000u) != 0;
    const uint32_t align = packed ? 64u : 2048u;
    const uint32_t start = (hs + align - 1u) & ~(align - 1u), stored = s2 ? s2 : s1;
    const uint64_t want = (uint64_t)start + stored;
    memcpy(f->kind, in + 48, 4);
    for (int k = 0; k < 4; k++) if ((uint8_t)f->kind[k] < 32 || (uint8_t)f->kind[k] > 126) f->kind[k] = 0;
    if (cnt == 0 && s1 == 0) { f->data = malloc(1); f->files = calloc(1, sizeof *f->files); return f->data && f->files ? 0 : -1; }   /* empty */
    if (hs < 64 || hs > MAX_FILE || s1 > MAX_FILE || want > MAX_FILE || want > avail || cnt > 4096) { say(err, cap, "a container that does not fit"); return -1; }
    uint8_t *raw = malloc((size_t)want);
    if (!raw) { say(err, cap, "out of memory"); return -1; }
    memcpy(raw, in, (size_t)want);
    p2g_cipher c;
    if (key) { uint8_t k[4]; wr32(k, key); p2g_cipher_init(&c, k, 4); }
    /* the file table: records of 0x60 from +0x40, the first 0x30 encrypted: a name (32 bytes),
     * then u32 offset, size (in the unpacked payload), pointer table offset, its size */
    f->files = calloc(cnt ? cnt : 1, sizeof *f->files);
    if (!f->files) { free(raw); say(err, cap, "out of memory"); return -1; }
    for (uint32_t i = 0; i < cnt; i++) {
        const uint32_t r = 0x40u + 0x60u * i;
        if (r + 0x30u > hs) break;
        uint8_t rec[0x30];
        memcpy(rec, raw + r, sizeof rec);
        if (key) p2g_cipher_decrypt(&c, rec, sizeof rec);
        p2g_sub *e = &f->files[f->nfiles];
        memcpy(e->name, rec, 32);
        e->name[32] = 0;
        for (int k = 0; k < 32 && e->name[k]; k++) if ((uint8_t)e->name[k] < 32 || (uint8_t)e->name[k] > 126) e->name[k] = '_';
        e->off = rd32(rec + 32);
        e->size = rd32(rec + 36);
        if (e->off > s1 || e->size > s1 - e->off) continue;   /* not a sane record: skip it */
        f->nfiles++;
    }
    uint8_t *p = raw + start;
    if (key) {
        uint32_t enc = stored;
        if (packed && s2) { const uint32_t lim = ((stored ^ (stored >> 11)) & 0xE0u) + 32u; if (lim < enc) enc = lim; }
        p2g_cipher_decrypt(&c, p, enc);
    }
    uint8_t *u = malloc(s1 ? s1 : 1);
    if (!u) { free(raw); p2g_file_free(f); say(err, cap, "out of memory"); return -1; }
    long got = (long)s1;
    if (s2 && packed) got = stbi_zlib_decode_noheader_buffer((char *)u, (int)s1, (const char *)p, (int)s2);
    else if (s2) got = p2g_lz_decode(p, s2, u, s1);
    else memcpy(u, p, s1);
    free(raw);
    if (got != (long)s1) { free(u); p2g_file_free(f); say(err, cap, "does not unpack (%ld of %u bytes)", got, s1); return -1; }
    f->data = u;
    f->len = s1;
    return 0;
}

int p2g_read(p2g_disc *d, int index, p2g_file *f, char *err, size_t cap) {
    memset(f, 0, sizeof *f);
    if (!d || index < 0 || index >= d->n) { say(err, cap, "no file %d", index); return -1; }
    uint8_t h[64];
    if (rd_at(d->f, d->at[index], h, sizeof h)) { say(err, cap, "file %d: cannot read it", index); return -1; }
    uint64_t want = container_size(h);
    if (want > d->room[index]) want = d->room[index];
    if (want < 64) want = 64;
    if (want > MAX_FILE) { say(err, cap, "file %d: a container that does not fit", index); return -1; }
    uint8_t *raw = malloc((size_t)want);
    if (!raw || rd_at(d->f, d->at[index], raw, (size_t)want)) { free(raw); say(err, cap, "file %d: cannot read it", index); return -1; }
    char why[160];
    const int r = p2g_unpack(raw, (size_t)want, f, why, sizeof why);
    free(raw);
    if (r) say(err, cap, "file %d: %s", index, why);
    return r;
}

void p2g_file_free(p2g_file *f) {
    if (!f) return;
    free(f->data);
    free(f->files);
    memset(f, 0, sizeof *f);
}

/* ---- Files by name: the archive's index (file.fpb +0x4000) ----
 *
 * u32 n at +0x4004, then n x {u32 CRC-32 of the name, u32 place} from +0x4010 (the game's lookup:
 * 0x08B8B174 hashes with 0x08804590, a plain CRC-32). The place: bit 31 MEDIA.FPB, & 0x7FFFF800
 * the start, the low 11 bits the bytes short of the end. */

uint32_t p2g_crc32(const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* boost.fpb (what the game loads at the start, the English patch's texts among it) has its own
 * index: u32 n at +4, n x {u32 CRC-32 of the name, u32 offset} from +0x10. It is looked at first. */
static int boost_named(p2g_disc *d, const char *name, p2g_file *f, char *err, size_t cap) {
    uint8_t h[8];
    if (!d->boost || rd_at(d->f, d->boost + 4, h, 4)) return -1;
    const uint32_t n = rd32(h), want = p2g_crc32(name, strlen(name));
    for (uint32_t i = 0; i < n && n < 4096; i++) {
        if (rd_at(d->f, d->boost + 0x10 + 8ll * i, h, 8)) return -1;
        if (rd32(h) != want) continue;
        const uint32_t start = rd32(h + 4);
        uint8_t hd[64];
        if (start >= d->boost_size || rd_at(d->f, d->boost + start, hd, sizeof hd)) return -1;
        const uint64_t len = container_size(hd);
        if (!len || len > MAX_FILE || len > d->boost_size - start) return -1;
        uint8_t *raw = malloc((size_t)len);
        if (!raw || rd_at(d->f, d->boost + start, raw, (size_t)len)) { free(raw); return -1; }
        const int r = p2g_unpack(raw, (size_t)len, f, err, cap);
        free(raw);
        return r;
    }
    return -1;
}

int p2g_read_named(p2g_disc *d, const char *name, p2g_file *f, char *err, size_t cap) {
    memset(f, 0, sizeof *f);
    if (d && boost_named(d, name, f, NULL, 0) == 0) return 0;
    memset(f, 0, sizeof *f);
    uint8_t h[8];
    if (!d || rd_at(d->f, d->fpb + 0x4004, h, 4)) { say(err, cap, "cannot read the archive's index"); return -1; }
    const uint32_t n = rd32(h), want = p2g_crc32(name, strlen(name));
    if (n > 100000) { say(err, cap, "the archive's index is not as expected"); return -1; }
    for (uint32_t i = 0; i < n; i++) {
        if (rd_at(d->f, d->fpb + 0x4010 + 8ll * i, h, 8)) break;
        if (rd32(h) != want) continue;
        const uint32_t place = rd32(h + 4), start = place & 0x7FFFF800u;
        const int media = (place >> 31) != 0;
        const int64_t base = media ? d->media : d->fpb;
        const uint32_t total = media ? d->media_size : d->fpb_size;
        if ((media && !d->media) || start >= total) break;
        uint8_t hd[64];
        if (rd_at(d->f, base + start, hd, sizeof hd)) break;
        uint64_t len = container_size(hd);
        if (!len || len > MAX_FILE || len > total - start) { say(err, cap, "%s: not a container", name); return -1; }
        uint8_t *raw = malloc((size_t)len);
        if (!raw || rd_at(d->f, base + start, raw, (size_t)len)) { free(raw); say(err, cap, "%s: cannot read it", name); return -1; }
        const int r = p2g_unpack(raw, (size_t)len, f, err, cap);
        free(raw);
        return r;
    }
    say(err, cap, "%s: not on this disc", name);
    return -1;
}

/* ---- Item names (found with our tools, drops session 2026-12-18) ----
 *
 * ga_TextDic.nbl holds General.bin (0), Other.bin (1) and Weapon.bin (2): u16 groups, that many u16
 * first-name numbers; u16 names + 1, that many u16 offsets in the text; u16 text length, the text
 * (one byte a character, names back to back); padded to 2; the characters, UTF-16, one per code
 * (0x089F4D90 sets them up, 0x089F4DE0 copies a name). The game's item name (0x08ACD5F8 ->
 * 0x08ACD3B4): category c = code byte 0; a table (0x08E3E958) gives its file and first group;
 * weapons (c 1): group = {0, 28, 55, 82}[byte 3] + byte 1 - 1; c 2: first + byte 3; others: first +
 * byte 1 - 1; the name is the group's first + byte 2 (c 7: + 0). Checked: 03040500 is "Heart Key
 * Spellstone", the item the user picked up. */

typedef struct {
    const uint8_t *text, *chars;
    const uint16_t *a, *b;            /* little-endian u16 arrays inside the file */
    uint32_t na, nb, ntext, nchars;
} dict;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int dict_parse(const uint8_t *f, size_t n, dict *d) {
    memset(d, 0, sizeof *d);
    size_t p = 0;
    if (n < 2) return -1;
    d->na = rd16(f);
    p = 2;
    if (p + 2u * d->na + 2 > n) return -1;
    d->a = (const uint16_t *)(f + p);
    p += 2u * d->na;
    d->nb = rd16(f + p);
    p += 2;
    if (p + 2u * d->nb + 2 > n) return -1;
    d->b = (const uint16_t *)(f + p);
    p += 2u * d->nb;
    d->ntext = rd16(f + p);
    p += 2;
    if (p + d->ntext > n) return -1;
    d->text = f + p;
    p += d->ntext;
    p += p & 1u;
    d->chars = f + p;
    d->nchars = (uint32_t)((n - p) / 2);
    return 0;
}

static uint16_t arr16(const uint16_t *a, uint32_t i) { return rd16((const uint8_t *)a + 2u * i); }

/* Name number i as UTF-8 into out; 0, or -1 when there is none. */
static int dict_name(const dict *d, uint32_t i, char *out, size_t cap) {
    if (i + 1 >= d->nb || cap < 4) return -1;
    const uint32_t from = arr16(d->b, i), to = arr16(d->b, i + 1);
    if (from > to || to > d->ntext) return -1;
    size_t o = 0;
    for (uint32_t k = from; k < to; k++) {
        const uint8_t c = d->text[k];
        uint32_t u = c < d->nchars ? rd16(d->chars + 2u * c) : '?';
        if (u < 0x20) u = '?';
        if (u < 0x80) { if (o + 1 >= cap) break; out[o++] = (char)u; }
        else if (u < 0x800) { if (o + 2 >= cap) break; out[o++] = (char)(0xC0 | u >> 6); out[o++] = (char)(0x80 | (u & 63)); }
        else { if (o + 3 >= cap) break; out[o++] = (char)(0xE0 | u >> 12); out[o++] = (char)(0x80 | (u >> 6 & 63)); out[o++] = (char)(0x80 | (u & 63)); }
    }
    out[o] = 0;
    return 0;
}

static const struct { uint8_t file, first; const char *label; } CATS[] = {
    { 0xFF, 0, "" }, { 2, 0x00, "Weapon" }, { 1, 0x2E, "Line shield" }, { 1, 0x1E, "Item" }, { 1, 0x00, "Skill" },
    { 1, 0x0D, "Bullet" }, { 1, 0x17, "Technique" }, { 0, 0x2D, "Mission disc" }, { 1, 0x32, "Unit" }, { 1, 0x22, "Clothes" },
    { 1, 0x28, "Parts" }, { 0, 0x12, "Room goods" }, { 0, 0x10, "Trap" }, { 0, 0x17, "General" }, { 0, 0x29, "Device" },
    { 0, 0x2A, "Code" }, { 0xFF, 0, "" }, { 0, 0x2B, "Other" },
};
#define NCATS ((int)(sizeof CATS / sizeof *CATS))
static const uint8_t WEAPON_SERIES[4] = { 0, 28, 55, 82 };

const char *p2g_category(int c) { return c > 0 && c < NCATS ? CATS[c].label : ""; }

/* The groups category c owns in its file: [first, end). */
static uint32_t cat_end(int c, const dict *d) {
    uint32_t end = d->na;
    for (int k = 1; k < NCATS; k++)
        if (k != c && CATS[k].file == CATS[c].file && CATS[k].first > CATS[c].first && CATS[k].first < end) end = CATS[k].first;
    return end;
}

static int blank(const char *s) {
    return !s[0] || !strcmp(s, "0") || !strcmp(s, "1") || !strcmp(s, "Dummy");
}

int p2g_items(p2g_disc *disc, p2g_item_fn fn, void *ctx, char *err, size_t cap) {
    p2g_file tf;
    if (p2g_read_named(disc, "ga_TextDic.nbl", &tf, err, cap)) return -1;
    static const char *const FILES[3] = { "General.bin", "Other.bin", "Weapon.bin" };
    dict D[3];
    for (int k = 0; k < 3; k++) {
        int found = 0;
        for (int i = 0; i < tf.nfiles; i++)
            if (!strcmp(tf.files[i].name, FILES[k])) { found = !dict_parse(tf.data + tf.files[i].off, tf.files[i].size, &D[k]); break; }
        if (!found) { say(err, cap, "ga_TextDic.nbl: %s missing", FILES[k]); p2g_file_free(&tf); return -1; }
    }
    /* the Visiphone password items: password_item.unr, 23-byte records from +16: a 16-byte hash,
     * 0, the item's 4 code bytes, 0, 0x32 */
    uint32_t pw[512];
    int npw = 0;
    p2g_file pf;
    if (!p2g_read_named(disc, "xf_password_item.nbl", &pf, NULL, 0)) {
        for (int i = 0; i < pf.nfiles; i++) {
            if (strcmp(pf.files[i].name, "password_item.unr")) continue;
            const uint8_t *b = pf.data + pf.files[i].off;
            for (uint32_t o = 16; o + 23 <= pf.files[i].size && npw < 512; o += 23)
                pw[npw++] = (uint32_t)b[o + 17] << 24 | (uint32_t)b[o + 18] << 16 | (uint32_t)b[o + 19] << 8 | b[o + 20];
        }
        p2g_file_free(&pf);
    }
    int count = 0;
    char name[160];
    for (int c = 1; c < NCATS; c++) {
        if (CATS[c].file == 0xFF) continue;
        const dict *d = &D[CATS[c].file];
        const uint32_t end = cat_end(c, d);
        for (uint32_t g = CATS[c].first; g < end; g++) {
            const uint32_t first = arr16(d->a, g), last = g + 1 < d->na ? arr16(d->a, g + 1) : d->nb - 1;
            for (uint32_t e = 0; first + e < last && e < 256; e++) {
                if (c == 7 && e > 0) break;
                if (dict_name(d, first + e, name, sizeof name) || blank(name)) continue;
                uint32_t b1, b3 = 0;
                if (c == 1) {
                    int s = 3;
                    while (s > 0 && g < WEAPON_SERIES[s]) s--;
                    b3 = (uint32_t)s;
                    b1 = g - WEAPON_SERIES[s] + 1;
                } else if (c == 2) { b1 = 1; b3 = g - CATS[c].first; }
                else b1 = g - CATS[c].first + 1;
                if (b1 > 255 || b3 > 255) continue;
                const uint32_t code = (uint32_t)c << 24 | b1 << 16 | e << 8 | b3;
                int visi = 0;
                for (int k = 0; k < npw && !visi; k++)
                    visi = (pw[k] & 0xFFFFFF00u) == (code & 0xFFFFFF00u) && (c != 1 || (pw[k] & 0xFFu) == b3);
                fn(ctx, code, c, name, visi);
                count++;
            }
        }
    }
    p2g_file_free(&tf);
    return count;
}

static void put_item_line(void *ctx, uint32_t code, int cat, const char *name, int visi) {
    fprintf((FILE *)ctx, "%08X\t%s\t%s%s\n", code, p2g_category(cat), name, visi ? "\tvisiphone" : "");
}

int p2g_write_items(const char *iso_path, const char *out_path, char *err, size_t cap) {
    p2g_disc *d = p2g_open(iso_path, err, cap);
    if (!d) return -1;
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.new", out_path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { say(err, cap, "cannot write %s", tmp); p2g_close(d); return -1; }
    fprintf(f, "# The game's item names, made from a PSP2i disc (infinityplus1-gamedata, or the server's --disc).\n"
               "# The game's own text: keep it to yourself. code<TAB>category<TAB>name[<TAB>visiphone]\n");
    const int n = p2g_items(d, put_item_line, f, err, cap);
    const int werr = ferror(f);
    fclose(f);
    p2g_close(d);
    if (n < 0 || werr) { remove(tmp); if (werr) say(err, cap, "cannot write %s", tmp); return -1; }
    remove(out_path);
    if (rename(tmp, out_path) != 0) { say(err, cap, "cannot write %s", out_path); remove(tmp); return -1; }
    return n;
}

/* ---- "Pack" archives (the game's AFS: su_ItemAreaDrop.pac and the item packs) ----
 *
 * Found with our tools (drops, 2026-12-18): "Pack", then a header encrypted with a stream keyed
 * from its own bytes 8-15 (0x08DA56A8, 0x08DA5754): a subtractive generator seeded 0x702101
 * (0x08DA52D4/0x08DA538C: 55 words, lag 24/31, signed, + 0x70000000 when negative) shuffles those 64
 * bits (0x08DA559C); the first resulting word seeds the generator again, (seed & 0x7F) numbers are
 * skipped, the next four are an xorshift state, and each header word w becomes
 * (rotl(w, a & 31) ^ d) + 0x01020409 (0x08DA5420; a, d: the state after its step). Decrypted:
 * +4 u16 0x100, u16 n; +16 n + 1 u16: file k starts at (its value + k) x 64 bytes, the last value
 * is the end. The English patch skips the stream for a block that starts with u16 0x100
 * (0x08DE0BD0): such a header is plain. */

typedef struct { int32_t t[56]; int i; } subrng;

static int32_t s32(int64_t v) { return (int32_t)(uint32_t)(uint64_t)v; }

static void subrng_refill(subrng *r) {
    for (int k = 1; k <= 24; k++) { int32_t v = s32((int64_t)r->t[k] - r->t[k + 31]); if (v < 0) v = s32((int64_t)v + 0x70000000); r->t[k] = v; }
    for (int k = 25; k <= 55; k++) { int32_t v = s32((int64_t)r->t[k] - r->t[k - 24]); if (v < 0) v = s32((int64_t)v + 0x70000000); r->t[k] = v; }
}

static void subrng_init(subrng *r, uint32_t seed) {
    memset(r, 0, sizeof *r);
    r->t[55] = (int32_t)seed;
    int32_t a3 = (int32_t)seed, a1 = 1;
    int a2 = 21;
    for (int k = 0; k < 54; k++, a2 += 21) {
        const int i = a2 % 55;
        r->t[i] = a1;
        a1 = s32((int64_t)a3 - a1);
        if (a1 < 0) a1 = s32((int64_t)a1 + 0x70000000);
        a3 = r->t[i];
    }
    for (int k = 0; k < 13; k++) subrng_refill(r);
    r->i = 55;
}

static uint32_t subrng_next(subrng *r) {
    if (++r->i >= 56) { subrng_refill(r); r->i = 1; }
    return (uint32_t)r->t[r->i];
}

static void pack_keys(const uint8_t hdr[16], uint32_t st[4]) {
    subrng r;
    subrng_init(&r, 0x702101u);
    uint8_t p[64], q[64];
    for (int i = 0; i < 64; i++) p[i] = (uint8_t)i;
    for (int s = 0; s < 64; s++) {
        const uint32_t idx = ((subrng_next(&r) & 0xFFFFu) * (uint32_t)(64 - s)) >> 16;
        q[s] = p[idx];
        p[idx] = p[63 - s];
    }
    const uint32_t in[2] = { rd32(hdr + 8), rd32(hdr + 12) };
    uint32_t out[2] = { 0, 0 };
    for (int s = 0; s < 64; s++)
        if ((in[s >> 5] >> (s & 31)) & 1u) out[q[s] >> 5] |= 1u << (q[s] & 31);
    subrng_init(&r, out[0]);
    for (uint32_t k = 0; k < (out[0] & 0x7Fu); k++) subrng_next(&r);
    for (int k = 0; k < 4; k++) st[k] = subrng_next(&r);
}

static void pack_stream(uint8_t *buf, size_t len, uint32_t st[4]) {
    uint32_t a3 = st[0], t2 = st[1], t1 = st[2], a2 = st[3];
    for (size_t k = 0; k + 4 <= len; k += 4) {
        uint32_t t = a3 ^ (a3 << 11);
        t ^= t >> 8;
        const uint32_t a2n = a2 ^ (a2 >> 19) ^ t;
        a3 = t2; t2 = t1; t1 = a2; a2 = a2n;
        uint32_t w = rd32(buf + k);
        const unsigned n = a3 & 31u;
        if (n) w = (w << n) | (w >> (32 - n));
        wr32(buf + k, (w ^ a2) + 0x01020409u);
    }
}

/* The files of a Pack found by name: where each starts (bytes from the Pack), how many. */
static int pack_open(p2g_disc *d, const char *name, int64_t *base, uint32_t *room, uint32_t **starts, int *n, char *err, size_t cap) {
    uint8_t h[8];
    if (rd_at(d->f, d->fpb + 0x4004, h, 4)) { say(err, cap, "cannot read the archive's index"); return -1; }
    const uint32_t cnt = rd32(h), want = p2g_crc32(name, strlen(name));
    for (uint32_t i = 0; i < cnt && cnt < 100000; i++) {
        if (rd_at(d->f, d->fpb + 0x4010 + 8ll * i, h, 8)) break;
        if (rd32(h) != want) continue;
        const uint32_t place = rd32(h + 4), start = place & 0x7FFFF800u;
        const int media = (place >> 31) != 0;
        if (media && !d->media) break;
        const uint32_t total = media ? d->media_size : d->fpb_size;
        if (start >= total) break;
        *base = (media ? d->media : d->fpb) + start;
        *room = total - start;
        uint8_t hd[16];
        if (rd_at(d->f, *base, hd, 16) || memcmp(hd, "Pack", 4)) { say(err, cap, "%s: not a Pack", name); return -1; }
        uint32_t st[4];
        int plain = rd16(hd + 4) == 0x100;
        uint8_t first[12];
        memcpy(first, hd + 4, 12);
        if (!plain) { pack_keys(hd, st); pack_stream(first, 12, st); }
        const uint32_t v = rd32(first);
        if ((v & 0xFCFFu) != 0) { say(err, cap, "%s: its header does not decode", name); return -1; }
        const uint32_t files = v >> 16, hsize = (files * 2u + 18u + 3u) & ~3u;
        uint8_t *hb = malloc(hsize);
        if (!hb || rd_at(d->f, *base, hb, hsize)) { free(hb); say(err, cap, "%s: cannot read it", name); return -1; }
        if (!plain) { pack_keys(hb, st); pack_stream(hb + 4, hsize - 4, st); }
        uint32_t *s = malloc(sizeof *s * (files + 1));
        if (!s) { free(hb); return -1; }
        /* places are u16 in 64-byte units; they wrap at 65536 units (4 MB): keep them rising */
        uint32_t add = 0, prev = 0;
        for (uint32_t k = 0; k <= files; k++) {
            const uint32_t u = rd16(hb + 16 + 2 * k);
            if (k && u + add < prev) add += 65536u;
            s[k] = (u + add + k) * 64u;   /* file k sits k more units on (seen in every file of the area Pack) */
            prev = u + add;
        }
        free(hb);
        *starts = s;
        *n = (int)files;
        return 0;
    }
    say(err, cap, "%s: not on this disc", name);
    return -1;
}

/* ---- Drop tables (su_ItemAreaDrop.pac) ----
 *
 * File k of the Pack (0x08ABD4C4..0x08ABD550): k = ((set x 5 + tier) x 4 + type) for a field, with
 * set = (an area field & 15) - 1 (0x08ABC7F8), tier 0 below level 100, 1 below 200, 2 above, 3
 * (= +12) in a special case, type the player's (0 Hunter .. 3 Vanguard, 0x08ABC834); 680 + tier x
 * 10 + set otherwise. Each holds a.unr, e.unr, o.unr (NUR: data from +0x1C, a root at +8's offset):
 *   e.unr: root {u16, u16 n, ptr, ptr}: n x 16 bytes (an enemy's own item: 3 codes, 2 u16
 *          thresholds), then n x 42 (the enemy's drop: type, type, 3 u16 kinds, 5 u16 rares, u16
 *          meseta min, max, 5 rare item codes). Row k is enemy type k.
 *   a.unr: root {u32 n, ptr}: n x 24 (an item code, 10 u16 thresholds): the area's list.
 *   o.unr: root {u32 n, ptr}: n x 72 (4 x {3 codes, 3 u16 thresholds}): breakable objects.
 * The game keeps the files as loaded (owner+312 e, +316 a, +320 o: 0x08ABD5AC). */

static int unr_n(const uint8_t *f, size_t len, int kind, uint32_t *n) {
    if (len < 0x1C + 8 || memcmp(f, "NUR", 3)) return -1;
    const uint32_t root = rd32(f + 8);
    if (root + 8 > len) return -1;
    *n = kind == 'e' ? rd16(f + root + 2) : rd32(f + root);
    const uint32_t row = kind == 'e' ? 58u : kind == 'a' ? 24u : 72u;
    return *n < 4096 && 0x1Cu + (uint64_t)*n * row <= root ? 0 : -1;
}

int p2g_droptables(p2g_disc *d, p2g_table_fn fn, void *ctx, char *err, size_t cap) {
    int64_t base;
    uint32_t room, *starts = NULL;
    int n;
    if (pack_open(d, "su_ItemAreaDrop.pac", &base, &room, &starts, &n, err, cap)) return -1;
    int done = 0;
    for (int k = 0; k < n; k++) {
        p2g_drop_table t;
        memset(&t, 0, sizeof t);
        t.index = k;
        const uint32_t from = starts[k], to = starts[k + 1];
        if (to <= from || to > room || to - from > MAX_FILE) continue;
        uint8_t *raw = malloc(to - from);
        p2g_file f;
        if (!raw || rd_at(d->f, base + from, raw, to - from) || p2g_unpack(raw, to - from, &f, NULL, 0)) { free(raw); continue; }
        free(raw);
        for (int i = 0; i < f.nfiles; i++) {
            const uint8_t *b = f.data + f.files[i].off;
            const size_t len = f.files[i].size;
            uint32_t m;
            if (!strcmp(f.files[i].name, "e.unr") && !unr_n(b, len, 'e', &m)) { t.e_n = (int)m; t.e_own = b + 0x1C; t.e_rows = b + 0x1C + 16u * m; }
            else if (!strcmp(f.files[i].name, "a.unr") && !unr_n(b, len, 'a', &m)) { t.a_n = (int)m; t.a_rows = b + 0x1C; }
            else if (!strcmp(f.files[i].name, "o.unr") && !unr_n(b, len, 'o', &m)) { t.o_n = (int)m; t.o_rows = b + 0x1C; }
        }
        if (t.e_n || t.a_n || t.o_n) { fn(ctx, &t); done++; }
        p2g_file_free(&f);
    }
    free(starts);
    return done;
}

int p2g_enemy_names(p2g_disc *d, char names[][32], int max, char *err, size_t cap) {
    p2g_file f;
    if (p2g_read_named(d, "ga_Text_J.nbl", &f, err, cap)) return -1;
    int n = 0;
    for (int i = 0; i < f.nfiles; i++) {
        if (strcmp(f.files[i].name, "EnemyText_J.bin")) continue;
        const uint8_t *b = f.data + f.files[i].off;
        const uint32_t len = f.files[i].size;
        if (len < 12) break;
        /* u32 size, u32 8, then u32 offsets up to the first name; entry 0 is not a name */
        const uint32_t first = len >= 16 ? rd32(b + 12) : 0;
        const uint32_t count = first > 12 && first <= len ? (first - 8) / 4 : 0;
        for (uint32_t k = 0; k < count && n < max; k++) {
            uint32_t o = rd32(b + 8 + 4 * k), p = 0;
            names[n][0] = 0;
            for (; o + 1 < len && k > 0; o += 2) {
                const unsigned u = b[o] | b[o + 1] << 8;
                if (!u || p + 2 >= 32) break;
                /* the English names use a few full-width forms: the ideographic space (YG-01Z BUG) and the like */
                const unsigned a = u == 0x3000 ? 0x20 : u >= 0xFF01 && u <= 0xFF5E ? u - 0xFEE0 : u;
                names[n][p++] = a < 0x80 ? (char)a : '?';
            }
            names[n][p] = 0;
            n++;
        }
        break;
    }
    p2g_file_free(&f);
    return n;
}


/* ---- Area names (areas.txt) ----
 *
 * The roll's table (0x08ABD2D0): the current quest's data (quest.xnr, owner+824) holds its areas,
 * 64-byte records {i16 id, i16 field kind, ...} (root +16, count +20); the area being played
 * (+524) gives a kind k (6-21), the map number (+528; the quest's first: root +38) a v; the key
 * k x 10000 + v is looked up in a table of 78 {u32 low, u32 high, u32 set} in the game's code
 * (0x08E3D018, read from the disc's EBOOT.BIN or BOOT.BIN), and the set (0-33) gives files set x 20 ...
 * Each quest's pack has a text.bin (as the other texts: u32 size, u32 8, u32 offsets, UTF-16):
 * string 1 is the mission's name, 2 the field's. A set is named by the fields and missions whose
 * first area falls in it, most quests first. The other 30 files (680+) are for missions the game
 * makes up (a field number & 15 from the quest manager's +6172: 0x08ABC7F8), not named here. */
#define AREA_TABLE 0x08E3D018u
#define AREA_KEYS 78
enum { AREA_SETS = 34, AREA_NAMES = 48 };
typedef struct { char s[AREA_NAMES][64]; int n[AREA_NAMES]; int k; } name_count;

static void count_name(name_count *c, const char *s) {
    for (int i = 0; i < c->k; i++) if (!strcmp(c->s[i], s)) { c->n[i]++; return; }
    if (c->k == AREA_NAMES) return;
    snprintf(c->s[c->k], sizeof c->s[c->k], "%s", s);
    c->n[c->k++] = 1;
}

/* string k of a text file, as UTF-8 (the full-width forms as plain ones) */
static void text_string(const uint8_t *b, uint32_t len, uint32_t k, char *out, size_t cap) {
    out[0] = 0;
    if (len < 16) return;
    const uint32_t first = rd32(b + 12);
    if (first < 12 || first > len || k >= (first - 8) / 4) return;
    size_t p = 0;
    for (uint32_t o = rd32(b + 8 + 4 * k); o + 1 < len; o += 2) {
        unsigned u = b[o] | b[o + 1] << 8;
        if (!u || p + 4 >= cap) break;
        if (u == 0x3000 || u == '\n') u = ' ';
        else if (u >= 0xFF01 && u <= 0xFF5E) u -= 0xFEE0;
        if (u >= 0xD800 && u <= 0xDFFF) u = '?';
        if (u < 0x80) out[p++] = (char)u;
        else if (u < 0x800) { out[p++] = (char)(0xC0 | u >> 6); out[p++] = (char)(0x80 | (u & 63)); }
        else { out[p++] = (char)(0xE0 | u >> 12); out[p++] = (char)(0x80 | (u >> 6 & 63)); out[p++] = (char)(0x80 | (u & 63)); }
    }
    while (p && out[p - 1] == ' ') p--;
    out[p] = 0;
}

/* the 78 keys, from the game's code on the disc (an ELF: its sections give where an address is) */
static int area_keys_in(p2g_disc *d, const char *file, uint32_t keys[AREA_KEYS][3]) {
    int64_t at;
    uint32_t size;
    uint8_t h[52];
    if (iso_find(d->f, file, &at, &size) || size < 52 || rd_at(d->f, at, h, 52) || memcmp(h, "\x7f" "ELF", 4)) return -1;
    const uint32_t shoff = rd32(h + 32), shn = rd16(h + 48);
    for (uint32_t i = 0; i < shn && i < 64; i++) {
        uint8_t s[40];
        if ((uint64_t)shoff + 40u * (i + 1) > size || rd_at(d->f, at + shoff + 40 * i, s, 40)) return -1;
        const uint32_t addr = rd32(s + 12), off = rd32(s + 16), len = rd32(s + 20);
        if (rd32(s + 4) != 1 || AREA_TABLE < addr || AREA_TABLE + 12u * AREA_KEYS > addr + len) continue;
        if ((uint64_t)off + (AREA_TABLE - addr) + 12u * AREA_KEYS > size) return -1;
        uint8_t t[12 * AREA_KEYS];
        if (rd_at(d->f, at + off + (AREA_TABLE - addr), t, sizeof t)) return -1;
        for (int k = 0; k < AREA_KEYS; k++) {
            keys[k][0] = rd32(t + 12 * k); keys[k][1] = rd32(t + 12 * k + 4); keys[k][2] = rd32(t + 12 * k + 8);
            if (keys[k][0] > keys[k][1] || keys[k][2] >= AREA_SETS) return -1;   /* not the table */
        }
        return 0;
    }
    return -1;
}

/* the code as the game runs it: a patched disc's EBOOT.BIN, else BOOT.BIN (an unencrypted copy) */
static int area_keys(p2g_disc *d, uint32_t keys[AREA_KEYS][3]) {
    return area_keys_in(d, "PSP_GAME/SYSDIR/EBOOT.BIN", keys) && area_keys_in(d, "PSP_GAME/SYSDIR/BOOT.BIN", keys) ? -1 : 0;
}

/* does container `index` hold a file of this name (its table only: cheap) */
static int holds(p2g_disc *d, int index, const char *name) {
    uint8_t h[64];
    if (rd_at(d->f, d->at[index], h, 64) || memcmp(h, "NMLL", 4)) return 0;
    const uint32_t hs = rd32(h + 8), cnt = rd32(h + 12), key = rd32(h + 28);
    if (hs < 64 || hs > (1u << 20) || cnt > 4096) return 0;
    uint8_t *t = malloc(hs);
    if (!t || rd_at(d->f, d->at[index], t, hs)) { free(t); return 0; }
    p2g_cipher c;
    if (key) { uint8_t k[4]; wr32(k, key); p2g_cipher_init(&c, k, 4); }
    int found = 0;
    for (uint32_t i = 0; i < cnt && !found; i++) {
        const uint32_t r = 0x40u + 0x60u * i;
        if (r + 0x30u > hs) break;
        if (key) p2g_cipher_decrypt(&c, t + r, 0x30);
        found = !strncmp((const char *)t + r, name, 32);
    }
    free(t);
    return found;
}

int p2g_area_names(p2g_disc *d, p2g_area_fn fn, void *ctx, char *err, size_t cap) {
    static uint32_t keys[AREA_KEYS][3];
    if (area_keys(d, keys)) { say(err, cap, "the game's area table is not on this disc (an unencrypted PSP_GAME/SYSDIR/EBOOT.BIN or BOOT.BIN)"); return -1; }
    name_count *fields = calloc(AREA_SETS, sizeof *fields), *missions = calloc(AREA_SETS, sizeof *missions);
    if (!fields || !missions) { free(fields); free(missions); say(err, cap, "out of memory"); return -1; }
    int quests = 0;
    for (int i = 0; i < d->n; i++) {
        if (!holds(d, i, "quest.xnr")) continue;
        p2g_file f;
        if (p2g_read(d, i, &f, NULL, 0)) continue;
        const uint8_t *q = NULL, *tx = NULL;
        uint32_t ql = 0, tl = 0;
        for (int k = 0; k < f.nfiles; k++) {
            if (!strcmp(f.files[k].name, "quest.xnr")) { q = f.data + f.files[k].off; ql = f.files[k].size; }
            else if (!strcmp(f.files[k].name, "text.bin")) { tx = f.data + f.files[k].off; tl = f.files[k].size; }
        }
        const uint32_t root = q && ql >= 16 ? rd32(q + 8) : 0;
        if (q && tx && root >= 16 && (uint64_t)root + 40 <= ql) {
            const uint32_t lst = rd32(q + root + 16), n = rd32(q + root + 20);
            const int16_t first = (int16_t)rd16(q + root + 36), v = (int16_t)rd16(q + root + 38);
            int set = -1;
            for (uint32_t a = 0; a < n && a < 64 && (uint64_t)lst + 64u * (a + 1) <= ql; a++) {
                if ((int16_t)rd16(q + lst + 64 * a) != first) continue;
                const int kind = (int16_t)rd16(q + lst + 64 * a + 2);
                if (kind < 6 || kind > 21 || v < 0) break;
                const uint32_t key = (uint32_t)kind * 10000u + (uint32_t)v;
                for (int k = 0; k < AREA_KEYS; k++) if (key >= keys[k][0] && key <= keys[k][1]) { set = (int)keys[k][2]; break; }
                break;
            }
            char m[64], fl[64];
            text_string(tx, tl, 1, m, sizeof m);
            text_string(tx, tl, 2, fl, sizeof fl);
            if (set >= 0) {
                quests++;
                if (fl[0] && !strchr(fl, '?') && strcmp(fl, "Undecided") && strcmp(fl, "VR")) count_name(&fields[set], fl);
                /* a mission's ranks and its Infinity copy are one mission: "Undersea Ruins C", "... ∞" */
                size_t ml = strlen(m);
                if (ml > 4 && !strcmp(m + ml - 4, " \xE2\x88\x9E")) m[ml -= 4] = 0;
                if (ml > 2 && m[ml - 2] == ' ' && strchr("ABCS", m[ml - 1])) m[ml -= 2] = 0;
                if (m[0] && !strstr(m, "Check") && !strstr(m, "Photograph") && !strstr(m, "Test")) count_name(&missions[set], m);
            }
        }
        p2g_file_free(&f);
    }
    for (int s = 0; s < AREA_SETS; s++) {
        /* most quests first */
        name_count *c[2] = { &fields[s], &missions[s] };
        for (int w = 0; w < 2; w++)
            for (int i = 1; i < c[w]->k; i++)
                for (int j = i; j > 0 && c[w]->n[j] > c[w]->n[j - 1]; j--) {
                    char t[64]; const int tn = c[w]->n[j];
                    memcpy(t, c[w]->s[j], 64); memcpy(c[w]->s[j], c[w]->s[j - 1], 64); memcpy(c[w]->s[j - 1], t, 64);
                    c[w]->n[j] = c[w]->n[j - 1]; c[w]->n[j - 1] = tn;
                }
        p2g_area a;
        memset(&a, 0, sizeof a);
        a.set = s;
        a.quests = 0;
        for (int i = 0; i < fields[s].k; i++) a.quests += fields[s].n[i];
        /* the fields with at least half the first one's quests, two at most */
        for (int i = 0, o = 0; i < fields[s].k && i < 2 && fields[s].n[i] * 2 >= fields[s].n[0]; i++)
            o += snprintf(a.fields + o, sizeof a.fields - (size_t)o, "%s%s", i ? " / " : "", fields[s].s[i]);
        for (int i = 0, o = 0; i < missions[s].k && o < (int)sizeof a.missions - 70; i++)
            o += snprintf(a.missions + o, sizeof a.missions - (size_t)o, "%s%s", i ? ", " : "", missions[s].s[i]);
        fn(ctx, &a);
    }
    free(fields);
    free(missions);
    return quests;
}
/* droptables_game.bin (docs/server-admin.md "Drop tables"): "P2DT", u32 1, u32 tables; each:
 * u16 index, u16 e_n, u16 a_n, u16 o_n, then e_n x 16, e_n x 42, a_n x 24, o_n x 72 bytes, as in
 * the game. enemies.txt: type TAB name. areas.txt: set TAB fields TAB missions. */
typedef struct { FILE *f; int n; } tab_out;

static void put_table(void *ctx, const p2g_drop_table *t) {
    tab_out *o = (tab_out *)ctx;
    uint8_t h[8];
    h[0] = (uint8_t)t->index; h[1] = (uint8_t)(t->index >> 8);
    h[2] = (uint8_t)t->e_n; h[3] = (uint8_t)(t->e_n >> 8);
    h[4] = (uint8_t)t->a_n; h[5] = (uint8_t)(t->a_n >> 8);
    h[6] = (uint8_t)t->o_n; h[7] = (uint8_t)(t->o_n >> 8);
    fwrite(h, 1, 8, o->f);
    if (t->e_n) { fwrite(t->e_own, 16, (size_t)t->e_n, o->f); fwrite(t->e_rows, 42, (size_t)t->e_n, o->f); }
    if (t->a_n) fwrite(t->a_rows, 24, (size_t)t->a_n, o->f);
    if (t->o_n) fwrite(t->o_rows, 72, (size_t)t->o_n, o->f);
    o->n++;
}

static void put_area(void *ctx, const p2g_area *a) {
    fprintf((FILE *)ctx, "%d\t%s\t%s\n", a->set + 1, a->fields, a->missions);
}

int p2g_write_droptables(const char *iso_path, const char *dir, char *err, size_t cap) {
    p2g_disc *d = p2g_open(iso_path, err, cap);
    if (!d) return -1;
    char path[1100], tmp[1110];
    snprintf(path, sizeof path, "%s/droptables_game.bin", dir);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    tab_out o = { fopen(tmp, "wb"), 0 };
    if (!o.f) { say(err, cap, "cannot write %s", tmp); p2g_close(d); return -1; }
    uint8_t h[12] = { 'P', '2', 'D', 'T', 1, 0, 0, 0, 0, 0, 0, 0 };
    fwrite(h, 1, 12, o.f);
    const int n = p2g_droptables(d, put_table, &o, err, cap);
    fseek(o.f, 8, SEEK_SET);
    wr32(h, (uint32_t)o.n);
    fwrite(h, 1, 4, o.f);
    const int bad = ferror(o.f);
    fclose(o.f);
    static char names[512][32];
    const int en = n < 0 || bad ? -1 : p2g_enemy_names(d, names, 512, err, cap);
    if (en >= 0) {
        /* areas.txt: the sets' names (none on a disc without them: the tables still work) */
        char ap[1100];
        snprintf(ap, sizeof ap, "%s/areas.txt", dir);
        FILE *af = fopen(ap, "wb");
        if (af) {
            fprintf(af, "# The drop tables' area sets named from the game's missions, made from a PSP2i disc (keep it to\n"
                        "# yourself). set (1-34)<TAB>fields<TAB>missions, most played first\n");
            const int q = p2g_area_names(d, put_area, af, NULL, 0);
            fclose(af);
            if (q < 0) remove(ap);
        }
    }
    p2g_close(d);
    if (n < 0 || bad || en < 0) { remove(tmp); if (bad) say(err, cap, "cannot write %s", tmp); return -1; }
    remove(path);
    if (rename(tmp, path)) { remove(tmp); say(err, cap, "cannot write %s", path); return -1; }
    snprintf(path, sizeof path, "%s/enemies.txt", dir);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "# The game's enemy names by type, made from a PSP2i disc (keep it to yourself). type<TAB>name\n");
        for (int k = 1; k < en; k++) if (names[k][0]) fprintf(f, "%d\t%s\n", k, names[k]);
        fclose(f);
    }
    return n;
}

/* ---- Which disc an image is (UMD_DATA.BIN: "NPJH-50332|..." in the image's first sectors) ---- */
int p2g_disc_id(const char *iso_path, char *out, size_t cap) {
    if (cap) out[0] = '\0';
    FILE *f = fopen(iso_path, "rb");
    if (!f) return -1;
    char *b = (char *)malloc(0x20000);
    if (!b) { fclose(f); return -1; }
    const size_t n = fread(b, 1, 0x20000, f);
    fclose(f);
    int r = -1;
    for (size_t i = 0; i + 11 <= n && r; i++) {
        int ok = b[i + 4] == '-' && b[i + 10] == '|';
        for (int k = 0; ok && k < 4; k++) ok = b[i + k] >= 'A' && b[i + k] <= 'Z';
        for (int k = 5; ok && k < 10; k++) ok = b[i + k] >= '0' && b[i + k] <= '9';
        if (ok) { snprintf(out, cap, "%.10s", b + i); r = 0; }
    }
    free(b);
    return r;
}

int p2g_find_disc(const char *dir, char *out, size_t cap) {
    if (cap) out[0] = '\0';
#ifdef _WIN32
    char pat[1100];
    snprintf(pat, sizeof pat, "%s\\*.iso", dir && *dir ? dir : ".");
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        char path[1100], id[16];
        snprintf(path, sizeof path, "%s\\%s", dir && *dir ? dir : ".", fd.cFileName);
        if (!p2g_disc_id(path, id, sizeof id) && !strcmp(id, P2G_DISC_ID)) { FindClose(h); snprintf(out, cap, "%s", path); return 0; }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir && *dir ? dir : ".");
    if (!d) return -1;
    for (struct dirent *e; (e = readdir(d));) {
        const size_t n = strlen(e->d_name);
        if (n < 4 || strcasecmp(e->d_name + n - 4, ".iso")) continue;
        char path[1100], id[16];
        snprintf(path, sizeof path, "%s/%s", dir && *dir ? dir : ".", e->d_name);
        if (!p2g_disc_id(path, id, sizeof id) && !strcmp(id, P2G_DISC_ID)) { closedir(d); snprintf(out, cap, "%s", path); return 0; }
    }
    closedir(d);
#endif
    return -1;
}
