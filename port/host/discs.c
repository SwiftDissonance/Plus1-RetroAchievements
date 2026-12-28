/* PSP disc images (discs.h). */
#include "discs.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define fseek64 _fseeki64
#else
#define fseek64 fseeko
#endif

int disc_id(const char *iso, char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = fopen(iso, "rb");
    if (!f) return -1;
    char *b = (char *)malloc(0x20000);
    if (!b) { fclose(f); return -1; }
    const size_t n = fread(b, 1, 0x20000, f);
    fclose(f);
    int r = -1;
    /* UMD_DATA.BIN: "ULUS-10529|<hash>|0001|..." */
    for (size_t i = 0; i + 11 <= n && r; i++) {
        int ok = b[i + 4] == '-' && b[i + 10] == '|';
        for (int k = 0; ok && k < 4; k++) ok = b[i + k] >= 'A' && b[i + k] <= 'Z';
        for (int k = 5; ok && k < 10; k++) ok = b[i + k] >= '0' && b[i + k] <= '9';
        if (ok) { snprintf(out, cap, "%.10s", b + i); r = 0; }
    }
    free(b);
    return r;
}

int disc_is_psp2i(const char *iso) {
    char id[16];
    return disc_id(iso, id, sizeof id) == 0 && !strcmp(id, DISC_ID_PSP2I);
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int disc_find(FILE *f, const char *path, int64_t *off, uint32_t *size) {
    uint8_t pvd[2048];
    if (fseek64(f, 16 * 2048, SEEK_SET) != 0 || fread(pvd, 1, sizeof pvd, f) != sizeof pvd || memcmp(pvd + 1, "CD001", 5)) return -1;
    uint32_t lba = le32(pvd + 156 + 2), len = le32(pvd + 156 + 10);
    const char *part = path;
    while (*part == '/') part++;
    while (*part) {
        const char *end = strchr(part, '/');
        const size_t pl = end ? (size_t)(end - part) : strlen(part);
        if (len > (4u << 20)) return -1;
        uint8_t *d = (uint8_t *)malloc(len ? len : 1);
        if (!d) return -1;
        if (fseek64(f, (int64_t)lba * 2048, SEEK_SET) != 0 || fread(d, 1, len, f) != len) { free(d); return -1; }
        int found = 0;
        for (uint32_t i = 0; i < len;) {
            const uint32_t n = d[i];
            if (n == 0) { i = (i / 2048 + 1) * 2048; continue; }   /* records never cross a sector */
            if (n < 34 || i + n > len) break;
            const uint8_t *e = d + i;
            size_t nl = e[32];
            const char *nm = (const char *)e + 33;
            for (size_t k = 0; k < nl; k++) if (nm[k] == ';') { nl = k; break; }
            int eq = nl == pl;
            for (size_t k = 0; eq && k < pl; k++) {
                char a = nm[k], b = part[k];
                if (a >= 'a' && a <= 'z') a -= 32;
                if (b >= 'a' && b <= 'z') b -= 32;
                eq = a == b;
            }
            if (eq) { lba = le32(e + 2); len = le32(e + 10); found = 1; break; }
            i += n;
        }
        free(d);
        if (!found) return -1;
        part += pl;
        while (*part == '/') part++;
    }
    *off = (int64_t)lba * 2048;
    *size = len;
    return 0;
}

/* ---- SHA-1 (FIPS 180-1) ---- */

typedef struct { uint32_t h[5]; uint64_t len; uint8_t buf[64]; uint32_t n; } sha1_ctx;

static uint32_t rol(uint32_t x, int k) { return x << k | x >> (32 - k); }

static void sha1_block(sha1_ctx *c, const uint8_t *p) {
    uint32_t w[80], a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & cc) | (~b & d);           k = 0x5A827999u; }
        else if (i < 40) { f = b ^ cc ^ d;                    k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDCu; }
        else             { f = b ^ cc ^ d;                    k = 0xCA62C1D6u; }
        const uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_update(sha1_ctx *c, const uint8_t *p, size_t n) {
    c->len += n;
    while (n) {
        uint32_t k = 64 - c->n;
        if (k > n) k = (uint32_t)n;
        memcpy(c->buf + c->n, p, k);
        c->n += k; p += k; n -= k;
        if (c->n == 64) { sha1_block(c, c->buf); c->n = 0; }
    }
}

static void sha1_init(sha1_ctx *c) {
    static const uint32_t h0[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    memcpy(c->h, h0, sizeof h0);
    c->len = 0;
    c->n = 0;
}

static void sha1_final(sha1_ctx *c, uint8_t out[20]) {
    const uint64_t bits = c->len * 8;
    const uint8_t pad = 0x80, zero = 0;
    sha1_update(c, &pad, 1);
    while (c->n != 56) sha1_update(c, &zero, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha1_update(c, lenb, 8);
    for (int i = 0; i < 20; i++) out[i] = (uint8_t)(c->h[i / 4] >> (24 - 8 * (i % 4)));
}

void disc_sha1_mem(const void *p, size_t n, uint8_t out[20]) {
    sha1_ctx c;
    sha1_init(&c);
    sha1_update(&c, (const uint8_t *)p, n);
    sha1_final(&c, out);
}

int disc_sha1(FILE *f, int64_t off, uint64_t size, char out[41]) {
    sha1_ctx c;
    sha1_init(&c);
    if (fseek64(f, off, SEEK_SET) != 0) return -1;
    uint8_t *buf = (uint8_t *)malloc(1 << 16);
    if (!buf) return -1;
    while (size) {
        const size_t k = size < (1u << 16) ? (size_t)size : (1u << 16);
        if (fread(buf, 1, k, f) != k) { free(buf); return -1; }
        sha1_update(&c, buf, k);
        size -= k;
    }
    free(buf);
    uint8_t h[20];
    sha1_final(&c, h);
    for (int i = 0; i < 20; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
    return 0;
}

/* ---- the EBOOT ---- */

int disc_code_hash(const uint8_t *b, size_t len, uint32_t lo, uint32_t hi, uint64_t *hash) {
    if (len < 52 || memcmp(b, "\x7F" "ELF", 4) != 0) return -1;
    const uint32_t phoff = le32(b + 0x1C);
    const uint16_t phentsize = (uint16_t)(b[0x2A] | b[0x2B] << 8), phnum = (uint16_t)(b[0x2C] | b[0x2D] << 8);
    for (unsigned i = 0; i < phnum && (size_t)phoff + (i + 1u) * phentsize <= len; i++) {
        const uint8_t *ph = b + phoff + i * phentsize;
        const uint32_t type = le32(ph), off = le32(ph + 4), vaddr = le32(ph + 8), filesz = le32(ph + 16);
        if (type != 1 || vaddr > lo || hi > vaddr + filesz) continue;
        const size_t s = off + (lo - vaddr), e = off + (hi - vaddr);
        if (e > len) return -1;
        uint64_t h = 0xCBF29CE484222325ull;
        for (size_t k = s; k < e; k++) h = (h ^ b[k]) * 0x100000001B3ull;
        *hash = h;
        return 0;
    }
    return -1;
}

int disc_check_eboot(const char *iso, uint32_t lo, uint32_t hi, uint64_t want, char *why, size_t why_cap) {
    why[0] = '\0';
    FILE *f = fopen(iso, "rb");
    if (!f) { snprintf(why, why_cap, "cannot be read"); return -1; }
    int64_t off;
    uint32_t size;
    if (disc_find(f, "PSP_GAME/SYSDIR/EBOOT.BIN", &off, &size) != 0 || size < 64 || size > (64u << 20)) {
        fclose(f);
        snprintf(why, why_cap, "has no PSP_GAME/SYSDIR/EBOOT.BIN");
        return -1;
    }
    uint8_t *b = (uint8_t *)malloc(size);
    if (!b || fseek64(f, off, SEEK_SET) != 0 || fread(b, 1, size, f) != size) {
        free(b);
        fclose(f);
        snprintf(why, why_cap, "cannot be read");
        return -1;
    }
    fclose(f);
    uint64_t h = 0;
    int r = -1;
    if (!memcmp(b, "~PSP", 4)) snprintf(why, why_cap, "is the untranslated disc (its EBOOT is encrypted): apply the English patch to it first");
    else if (disc_code_hash(b, size, lo, hi, &h) != 0) snprintf(why, why_cap, "has an EBOOT that is not a plain PSP program");
    else if (h != want) snprintf(why, why_cap, "is another version of the game than this build was made from (code hash %016llX)", (unsigned long long)h);
    else r = 0;
    free(b);
    return r;
}
