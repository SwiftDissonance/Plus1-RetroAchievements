/* VCDIFF decoder (vcdiff.h), after RFC 3284 and xdelta3's extensions (the application
 * header, Hdr_Indicator 0x04; the window checksum, Win_Indicator 0x04: Adler-32 of the
 * target window, big-endian, after the three section lengths). */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include "win_io_shim.h"   /* Linux: the same calls on POSIX files */
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vcdiff.h"

#define VCD_DECOMPRESS 0x01
#define VCD_CODETABLE  0x02
#define VCD_APPHEADER  0x04

#define VCD_SOURCE  0x01
#define VCD_TARGET  0x02
#define VCD_ADLER32 0x04

enum { I_NOOP, I_ADD, I_RUN, I_COPY };

typedef struct { uint8_t type[2], size[2], mode[2]; } code;
static code g_table[256];
static int g_table_built;

/* The default code table (RFC 3284, 5.6). */
static void build_table(void) {
    if (g_table_built) return;
    int i = 0;
    memset(g_table, 0, sizeof g_table);
    g_table[i].type[0] = I_RUN; i++;                                     /* 0: RUN, size from the stream */
    for (int s = 0; s <= 17; s++) { g_table[i].type[0] = I_ADD; g_table[i].size[0] = (uint8_t)s; i++; }   /* 1-18 */
    for (int m = 0; m <= 8; m++) {                                       /* 19-162 */
        g_table[i].type[0] = I_COPY; g_table[i].size[0] = 0; g_table[i].mode[0] = (uint8_t)m; i++;
        for (int s = 4; s <= 18; s++) { g_table[i].type[0] = I_COPY; g_table[i].size[0] = (uint8_t)s; g_table[i].mode[0] = (uint8_t)m; i++; }
    }
    for (int m = 0; m <= 5; m++)                                         /* 163-234 */
        for (int a = 1; a <= 4; a++)
            for (int c = 4; c <= 6; c++) {
                g_table[i].type[0] = I_ADD; g_table[i].size[0] = (uint8_t)a;
                g_table[i].type[1] = I_COPY; g_table[i].size[1] = (uint8_t)c; g_table[i].mode[1] = (uint8_t)m; i++;
            }
    for (int m = 6; m <= 8; m++)                                         /* 235-246 */
        for (int a = 1; a <= 4; a++) {
            g_table[i].type[0] = I_ADD; g_table[i].size[0] = (uint8_t)a;
            g_table[i].type[1] = I_COPY; g_table[i].size[1] = 4; g_table[i].mode[1] = (uint8_t)m; i++;
        }
    for (int m = 0; m <= 8; m++) {                                       /* 247-255 */
        g_table[i].type[0] = I_COPY; g_table[i].size[0] = 4; g_table[i].mode[0] = (uint8_t)m;
        g_table[i].type[1] = I_ADD; g_table[i].size[1] = 1; i++;
    }
    g_table_built = 1;
}

static void fail(char *err, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

/* ---- reading ---- */

typedef struct { HANDLE f; uint64_t pos, size; uint8_t buf[1 << 16]; uint32_t n, at; } reader;

static int rd_open(reader *r, const wchar_t *path) {
    memset(r, 0, sizeof *r);
    r->f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (r->f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER s;
    GetFileSizeEx(r->f, &s);
    r->size = (uint64_t)s.QuadPart;
    return 0;
}

/* Next byte, or -1 at the end. */
static int rd_byte(reader *r) {
    if (r->at == r->n) {
        DWORD got = 0;
        if (!ReadFile(r->f, r->buf, sizeof r->buf, &got, NULL) || !got) return -1;
        r->n = got;
        r->at = 0;
    }
    r->pos++;
    return r->buf[r->at++];
}

static int rd_bytes(reader *r, uint8_t *dst, uint64_t n) {
    while (n) {
        if (r->at == r->n) {
            DWORD got = 0;
            if (!ReadFile(r->f, r->buf, sizeof r->buf, &got, NULL) || !got) return -1;
            r->n = got;
            r->at = 0;
        }
        uint32_t k = r->n - r->at;
        if (k > n) k = (uint32_t)n;
        memcpy(dst, r->buf + r->at, k);
        r->at += k; r->pos += k; dst += k; n -= k;
    }
    return 0;
}

/* RFC 3284 integer: base 128, most significant first, high bit = more. */
static int rd_varint(reader *r, uint64_t *v) {
    uint64_t x = 0;
    for (int i = 0; i < 10; i++) {
        const int b = rd_byte(r);
        if (b < 0) return -1;
        x = x << 7 | (uint64_t)(b & 0x7F);
        if (!(b & 0x80)) { *v = x; return 0; }
    }
    return -1;
}

static int mem_varint(const uint8_t **p, const uint8_t *end, uint64_t *v) {
    uint64_t x = 0;
    for (int i = 0; i < 10 && *p < end; i++) {
        const uint8_t b = *(*p)++;
        x = x << 7 | (uint64_t)(b & 0x7F);
        if (!(b & 0x80)) { *v = x; return 0; }
    }
    return -1;
}

static int read_at(HANDLE f, uint64_t off, uint8_t *dst, uint64_t n) {
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(f, li, NULL, FILE_BEGIN)) return -1;
    while (n) {
        const DWORD k = n > (1u << 30) ? (1u << 30) : (DWORD)n;
        DWORD got = 0;
        if (!ReadFile(f, dst, k, &got, NULL) || got != k) return -1;
        dst += k; n -= k;
    }
    return 0;
}

static uint32_t adler32(const uint8_t *p, size_t n) {
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521u;
        b %= 65521u;
    }
    return b << 16 | a;
}

/* ---- the header ---- */

static int read_header(reader *r, char *app, size_t app_cap, char *err, size_t cap) {
    uint8_t m[5];
    if (rd_bytes(r, m, 5) != 0 || m[0] != 0xD6 || m[1] != 0xC3 || m[2] != 0xC4) { fail(err, cap, "is not an xdelta (VCDIFF) patch"); return -1; }
    if (m[3] != 0x00 && m[3] != 'S') { fail(err, cap, "is a VCDIFF version this setup cannot read"); return -1; }
    if (m[4] & VCD_DECOMPRESS) { fail(err, cap, "uses xdelta's secondary compression, which this setup cannot apply: use the official patch file"); return -1; }
    if (m[4] & VCD_CODETABLE) { fail(err, cap, "uses its own code table, which this setup cannot apply"); return -1; }
    if (app && app_cap) app[0] = '\0';
    if (m[4] & VCD_APPHEADER) {
        uint64_t n;
        if (rd_varint(r, &n) != 0 || n > (1u << 20)) { fail(err, cap, "is damaged (header)"); return -1; }
        for (uint64_t i = 0; i < n; i++) {
            const int b = rd_byte(r);
            if (b < 0) { fail(err, cap, "is damaged (header)"); return -1; }
            if (app && i + 1 < app_cap) { app[i] = (char)b; app[i + 1] = '\0'; }
        }
    }
    return 0;
}

int vcdiff_info(const wchar_t *patch, char *app, size_t app_cap, char *err, size_t err_cap) {
    reader *r = (reader *)malloc(sizeof *r);
    if (!r) { fail(err, err_cap, "out of memory"); return -1; }
    if (rd_open(r, patch) != 0) { free(r); fail(err, err_cap, "cannot be read"); return -1; }
    const int rc = read_header(r, app, app_cap, err, err_cap);
    CloseHandle(r->f);
    free(r);
    return rc;
}

/* ---- applying ---- */

int vcdiff_apply(const wchar_t *source, const wchar_t *patch, const wchar_t *out, int max_windows,
                 vcdiff_progress progress, void *user, char *err, size_t cap) {
    build_table();
    int rc = -1, windows = 0;
    reader *r = (reader *)malloc(sizeof *r);
    HANDLE src = INVALID_HANDLE_VALUE, dst = INVALID_HANDLE_VALUE;
    uint8_t *seg = NULL, *tgt = NULL, *delta = NULL;
    uint64_t seg_cap = 0, tgt_cap = 0, delta_cap = 0, written = 0, src_size = 0;
    if (!r) { fail(err, cap, "out of memory"); return -1; }
    if (rd_open(r, patch) != 0) { free(r); fail(err, cap, "the patch cannot be read"); return -1; }
    if (read_header(r, NULL, 0, err, cap) != 0) goto done;
    src = CreateFileW(source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, NULL);
    if (src == INVALID_HANDLE_VALUE) { fail(err, cap, "the disc image cannot be read"); goto done; }
    {
        LARGE_INTEGER s;
        GetFileSizeEx(src, &s);
        src_size = (uint64_t)s.QuadPart;
    }
    if (out) {
        dst = CreateFileW(out, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (dst == INVALID_HANDLE_VALUE) { fail(err, cap, "cannot write the patched disc image (error %lu)", GetLastError()); goto done; }
    }
    for (;;) {
        const int ind = rd_byte(r);
        if (ind < 0) break;                                           /* the end of the patch */
        if (ind & ~(VCD_SOURCE | VCD_TARGET | VCD_ADLER32)) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
        uint64_t seg_len = 0, seg_pos = 0, delta_len;
        if (ind & (VCD_SOURCE | VCD_TARGET)) {
            if ((ind & VCD_SOURCE) && (ind & VCD_TARGET)) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
            if (rd_varint(r, &seg_len) != 0 || rd_varint(r, &seg_pos) != 0) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
        }
        if (rd_varint(r, &delta_len) != 0 || delta_len > (256u << 20) || seg_len > (256u << 20)) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
        if (delta_len > delta_cap) { free(delta); delta_cap = delta_len; delta = (uint8_t *)malloc(delta_cap ? delta_cap : 1); }
        if (!delta || rd_bytes(r, delta, delta_len) != 0) { fail(err, cap, "the patch is cut short (window %d)", windows); goto done; }

        /* the source segment */
        if (seg_len) {
            if (seg_len > seg_cap) { free(seg); seg_cap = seg_len; seg = (uint8_t *)malloc(seg_cap); }
            if (!seg) { fail(err, cap, "out of memory"); goto done; }
            if (ind & VCD_SOURCE) {
                if (seg_pos + seg_len > src_size || read_at(src, seg_pos, seg, seg_len) != 0) {
                    fail(err, cap, "the disc image is shorter than the one the patch was made for");
                    goto done;
                }
            } else if (dst == INVALID_HANDLE_VALUE || seg_pos + seg_len > written || read_at(dst, seg_pos, seg, seg_len) != 0) {
                fail(err, cap, "the patch is damaged (window %d)", windows);
                goto done;
            }
        }

        /* the delta: target length, indicator, section lengths, checksum, sections */
        const uint8_t *p = delta, *end = delta + delta_len;
        uint64_t tgt_len, data_len, inst_len, addr_len;
        if (mem_varint(&p, end, &tgt_len) != 0 || p >= end) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
        const uint8_t delta_ind = *p++;
        if (delta_ind) { fail(err, cap, "the patch uses compressed sections, which this setup cannot apply"); goto done; }
        if (mem_varint(&p, end, &data_len) != 0 || mem_varint(&p, end, &inst_len) != 0 || mem_varint(&p, end, &addr_len) != 0) {
            fail(err, cap, "the patch is damaged (window %d)", windows);
            goto done;
        }
        uint32_t want = 0;
        const int check = (ind & VCD_ADLER32) != 0;
        if (check) {
            if (end - p < 4) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
            want = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
            p += 4;
        }
        if ((uint64_t)(end - p) != data_len + inst_len + addr_len || tgt_len > (256u << 20)) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
        const uint8_t *data = p, *data_end = p + data_len;
        const uint8_t *inst = data_end, *inst_end = inst + inst_len;
        const uint8_t *addr = inst_end, *addr_end = addr + addr_len;
        if (tgt_len > tgt_cap) { free(tgt); tgt_cap = tgt_len; tgt = (uint8_t *)malloc(tgt_cap ? tgt_cap : 1); }
        if (!tgt) { fail(err, cap, "out of memory"); goto done; }

        uint64_t near_addr[4] = { 0, 0, 0, 0 }, same_addr[3 * 256];
        int next_near_slot = 0;
        memset(same_addr, 0, sizeof same_addr);
        uint64_t t = 0;
        while (inst < inst_end) {
            const code *c = &g_table[*inst++];
            uint64_t size[2] = { c->size[0], c->size[1] };
            for (int k = 0; k < 2; k++)
                if (c->type[k] != I_NOOP && size[k] == 0 && mem_varint(&inst, inst_end, &size[k]) != 0) {
                    fail(err, cap, "the patch is damaged (window %d)", windows);
                    goto done;
                }
            for (int k = 0; k < 2; k++) {
                const uint64_t n = size[k];
                if (c->type[k] == I_NOOP) continue;
                if (n > tgt_len - t) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
                if (c->type[k] == I_ADD) {
                    if (n > (uint64_t)(data_end - data)) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
                    memcpy(tgt + t, data, (size_t)n);
                    data += n;
                } else if (c->type[k] == I_RUN) {
                    if (data >= data_end) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
                    memset(tgt + t, *data++, (size_t)n);
                } else {
                    const uint64_t here = seg_len + t;
                    const int m = c->mode[k];
                    uint64_t a = 0, v;
                    if (m < 6) {
                        if (mem_varint(&addr, addr_end, &v) != 0) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
                        a = m == 0 ? v : m == 1 ? here - v : near_addr[m - 2] + v;
                    } else {
                        if (addr >= addr_end) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
                        a = same_addr[(m - 6) * 256 + *addr++];
                    }
                    if (a >= here) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
                    near_addr[next_near_slot] = a;
                    next_near_slot = (next_near_slot + 1) % 4;
                    same_addr[a % (3 * 256)] = a;
                    if (a + n <= seg_len) memcpy(tgt + t, seg + a, (size_t)n);
                    else if (a >= seg_len && a - seg_len + n <= t) memcpy(tgt + t, tgt + (a - seg_len), (size_t)n);
                    else for (uint64_t i = 0; i < n; i++) { const uint64_t q = a + i; tgt[t + i] = q < seg_len ? seg[q] : tgt[q - seg_len]; }
                }
                t += n;
            }
        }
        if (t != tgt_len) { fail(err, cap, "the patch is damaged (window %d)", windows); goto done; }
        if (check && adler32(tgt, (size_t)tgt_len) != want) {
            fail(err, cap, "the patch does not fit this disc image (it was made for another copy or version)");
            goto done;
        }
        if (dst != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            LARGE_INTEGER li;                                        /* a target segment's read moved it */
            li.QuadPart = (LONGLONG)written;
            if (!SetFilePointerEx(dst, li, NULL, FILE_BEGIN)) { fail(err, cap, "cannot write the patched disc image"); goto done; }
            for (uint64_t o = 0; o < tgt_len; o += w) {
                const DWORD k = tgt_len - o > (1u << 30) ? (1u << 30) : (DWORD)(tgt_len - o);
                if (!WriteFile(dst, tgt + o, k, &w, NULL) || w != k) { fail(err, cap, "cannot write the patched disc image (error %lu)", GetLastError()); goto done; }
            }
        }
        written += tgt_len;
        windows++;
        if (progress && progress(user, r->pos, r->size)) { fail(err, cap, "stopped"); goto done; }
        if (max_windows > 0 && windows >= max_windows) break;
    }
    if (!windows) { fail(err, cap, "the patch is empty"); goto done; }
    rc = 0;
done:
    if (dst != INVALID_HANDLE_VALUE) CloseHandle(dst);
    if (src != INVALID_HANDLE_VALUE) CloseHandle(src);
    CloseHandle(r->f);
    free(r);
    free(seg);
    free(tgt);
    free(delta);
    return rc;
}
