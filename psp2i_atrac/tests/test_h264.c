/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * Copyright (C) 2026 zmbkilla
 *
 * This file is part of psp2i_atrac.dll (the psp2i_atrac repository).
 *
 * It is free software; you can redistribute it and/or modify it under the
 * terms of the GNU Lesser General Public License as published by the Free
 * Software Foundation; either version 2.1 of the License, or (at your option)
 * any later version.
 *
 * It is distributed in the hope that it will be useful, but WITHOUT ANY
 * WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
 * A PARTICULAR PURPOSE. See the GNU Lesser General Public License for more
 * details (COPYING.LGPLv2.1, shipped in licenses/ next to the DLL).
/* test_h264: psp2i_atrac.dll's H.264 interface, loaded by name as programs do.
 *
 * The test writes its own small H.264 stream (Baseline profile, CAVLC): a
 * sequence and a picture parameter set, an IDR picture made only of I_PCM
 * macroblocks (raw samples, so the decoded picture must equal them exactly),
 * a P picture whose macroblocks are all skipped (it must equal the IDR
 * picture), and a second IDR picture with other samples. The picture is
 * 40x24, coded as 48x32 with cropping. The test checks each decoded picture,
 * its size and the time stamps, including the pictures handed out on draining.
 *
 * test_h264 [path to psp2i_atrac.dll]   (default: next to this program)
 * Exit code 0 when every check passes. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  define LIB_NAME "psp2i_atrac.dll"
static void *lib_open(const char *path) { return (void *)LoadLibraryA(path); }
static void *lib_sym(void *m, const char *n) { return (void *)GetProcAddress((HMODULE)m, n); }
static void exe_dir(char *out, size_t n) {
    GetModuleFileNameA(NULL, out, (DWORD)n);
    char *s = strrchr(out, '\\');
    if (s) s[1] = 0; else out[0] = 0;
}
#else
#  include <dlfcn.h>
#  include <unistd.h>
#  define LIB_NAME "libpsp2i_atrac.so"
static void *lib_open(const char *path) { return dlopen(path, RTLD_NOW); }
static void *lib_sym(void *m, const char *n) { return dlsym(m, n); }
static void exe_dir(char *out, size_t n) {
    ssize_t k = readlink("/proc/self/exe", out, n - 1);
    out[k > 0 ? k : 0] = 0;
    char *s = strrchr(out, '/');
    if (s) s[1] = 0; else out[0] = 0;
}
#endif

static int (*h_api)(void);
static void *(*h_open)(void);
static int (*h_decode)(void *, const uint8_t *, int, int64_t, const uint8_t *[3], int[3], int *, int *, int64_t *);
static void (*h_close)(void *);

static int g_checks, g_failed;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_failed++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the picture ---------------------------------------------------------------------------- */

#define W 40                 /* shown size */
#define H 24
#define MBW 3                /* coded size in macroblocks: 48x32 */
#define MBH 2
#define CW (MBW * 16)
#define CH (MBH * 16)

/* sample value of plane p (0 Y, 1 Cb, 2 Cr) at x, y in coded coordinates; never 0 */
static uint8_t sample(int seed, int p, int x, int y) { return (uint8_t)(1 + (x * 7 + y * 13 + p * 50 + seed * 31) % 254); }

/* ---- writing H.264: bits, Exp-Golomb, NAL units ----------------------------------------------- */

typedef struct { uint8_t buf[8192]; int bits; } bw;
static void put(bw *b, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        if ((v >> i) & 1) b->buf[b->bits >> 3] |= (uint8_t)(0x80 >> (b->bits & 7));
        b->bits++;
    }
}
static void ue(bw *b, uint32_t v) {            /* unsigned Exp-Golomb */
    uint32_t x = v + 1;
    int n = 0;
    while ((x >> n) > 1) n++;
    put(b, 0, n);
    put(b, x, n + 1);
}
static void se(bw *b, int v) { ue(b, v <= 0 ? (uint32_t)(-2 * v) : (uint32_t)(2 * v - 1)); }
static void align0(bw *b) { while (b->bits & 7) put(b, 0, 1); }
static void trailing(bw *b) { put(b, 1, 1); align0(b); }

typedef struct { uint8_t buf[16384]; int len; } stream;
/* start code, NAL header, payload with emulation prevention bytes */
static void nal(stream *s, int ref_idc, int type, const bw *b) {
    static const uint8_t sc[4] = { 0, 0, 0, 1 };
    memcpy(s->buf + s->len, sc, 4);
    s->len += 4;
    s->buf[s->len++] = (uint8_t)((ref_idc << 5) | type);
    int zeros = 0;
    for (int i = 0; i < b->bits / 8; i++) {
        const uint8_t c = b->buf[i];
        if (zeros >= 2 && c <= 3) { s->buf[s->len++] = 3; zeros = 0; }
        s->buf[s->len++] = c;
        zeros = c ? 0 : zeros + 1;
    }
}

static void sps(stream *s) {
    bw b = { { 0 }, 0 };
    put(&b, 66, 8);          /* profile_idc: Baseline */
    put(&b, 0, 8);           /* constraint flags */
    put(&b, 30, 8);          /* level_idc */
    ue(&b, 0);               /* seq_parameter_set_id */
    ue(&b, 0);               /* log2_max_frame_num_minus4: 4-bit frame_num */
    ue(&b, 2);               /* pic_order_cnt_type 2: display order = decoding order */
    ue(&b, 1);               /* max_num_ref_frames */
    put(&b, 0, 1);           /* gaps_in_frame_num_value_allowed_flag */
    ue(&b, MBW - 1);         /* pic_width_in_mbs_minus1 */
    ue(&b, MBH - 1);         /* pic_height_in_map_units_minus1 */
    put(&b, 1, 1);           /* frame_mbs_only_flag */
    put(&b, 1, 1);           /* direct_8x8_inference_flag */
    put(&b, 1, 1);           /* frame_cropping_flag: in 2-sample units for 4:2:0 */
    ue(&b, 0); ue(&b, (CW - W) / 2); ue(&b, 0); ue(&b, (CH - H) / 2);
    put(&b, 0, 1);           /* vui_parameters_present_flag */
    trailing(&b);
    nal(s, 3, 7, &b);
}

static void pps(stream *s) {
    bw b = { { 0 }, 0 };
    ue(&b, 0);               /* pic_parameter_set_id */
    ue(&b, 0);               /* seq_parameter_set_id */
    put(&b, 0, 1);           /* entropy_coding_mode_flag: CAVLC */
    put(&b, 0, 1);           /* bottom_field_pic_order_in_frame_present_flag */
    ue(&b, 0);               /* num_slice_groups_minus1 */
    ue(&b, 0); ue(&b, 0);    /* num_ref_idx_l0/l1_default_active_minus1 */
    put(&b, 0, 1);           /* weighted_pred_flag */
    put(&b, 0, 2);           /* weighted_bipred_idc */
    se(&b, 0); se(&b, 0); se(&b, 0); /* pic_init_qp/qs_minus26, chroma_qp_index_offset */
    put(&b, 1, 1);           /* deblocking_filter_control_present_flag */
    put(&b, 0, 1);           /* constrained_intra_pred_flag */
    put(&b, 0, 1);           /* redundant_pic_cnt_present_flag */
    trailing(&b);
    nal(s, 3, 8, &b);
}

/* an IDR picture: one I slice of I_PCM macroblocks carrying sample(seed, ...) */
static void idr(stream *s, int idr_id, int seed) {
    static bw b;
    memset(&b, 0, sizeof b);
    ue(&b, 0);               /* first_mb_in_slice */
    ue(&b, 7);               /* slice_type: I (all slices of the picture) */
    ue(&b, 0);               /* pic_parameter_set_id */
    put(&b, 0, 4);           /* frame_num */
    ue(&b, (uint32_t)idr_id);/* idr_pic_id */
    put(&b, 0, 1);           /* no_output_of_prior_pics_flag */
    put(&b, 0, 1);           /* long_term_reference_flag */
    se(&b, 0);               /* slice_qp_delta */
    ue(&b, 1);               /* disable_deblocking_filter_idc: off */
    for (int my = 0; my < MBH; my++)
        for (int mx = 0; mx < MBW; mx++) {
            ue(&b, 25);      /* mb_type: I_PCM */
            align0(&b);      /* pcm_alignment_zero_bits */
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) put(&b, sample(seed, 0, mx * 16 + x, my * 16 + y), 8);
            for (int p = 1; p <= 2; p++)
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++) put(&b, sample(seed, p, mx * 8 + x, my * 8 + y), 8);
        }
    trailing(&b);
    nal(s, 3, 5, &b);
}

/* a P picture whose macroblocks are all skipped: a copy of its reference */
static void p_skip(stream *s, int frame_num) {
    bw b = { { 0 }, 0 };
    ue(&b, 0);               /* first_mb_in_slice */
    ue(&b, 5);               /* slice_type: P (all slices of the picture) */
    ue(&b, 0);               /* pic_parameter_set_id */
    put(&b, (uint32_t)frame_num, 4);
    put(&b, 0, 1);           /* num_ref_idx_active_override_flag */
    put(&b, 0, 1);           /* ref_pic_list_modification_flag_l0 */
    put(&b, 0, 1);           /* adaptive_ref_pic_marking_mode_flag */
    se(&b, 0);               /* slice_qp_delta */
    ue(&b, 1);               /* disable_deblocking_filter_idc */
    ue(&b, MBW * MBH);       /* mb_skip_run: every macroblock */
    trailing(&b);
    nal(s, 2, 1, &b);
}

/* ---- checking a decoded picture ---------------------------------------------------------------- */

static int same_picture(int seed, const uint8_t *pl[3], const int st[3]) {
    for (int p = 0; p < 3; p++) {
        const int w = p ? W / 2 : W, h = p ? H / 2 : H;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (pl[p][(size_t)y * st[p] + x] != sample(seed, p, x, y)) {
                    printf("  plane %d at %d,%d: %d, expected %d\n", p, x, y, pl[p][(size_t)y * st[p] + x], sample(seed, p, x, y));
                    return 0;
                }
    }
    return 1;
}

typedef struct { int seed; int64_t pts; } expect;

int main(int argc, char **argv) {
    char path[1024];
    if (argc > 1) snprintf(path, sizeof path, "%s", argv[1]);
    else { exe_dir(path, sizeof path - 32); strcat(path, LIB_NAME); }
    void *m = lib_open(path);
    if (!m) { printf("FAIL: cannot load %s\n", path); return 1; }
    *(void **)&h_api = lib_sym(m, "psp2i_h264_api");
    *(void **)&h_open = lib_sym(m, "psp2i_h264_open");
    *(void **)&h_decode = lib_sym(m, "psp2i_h264_decode");
    *(void **)&h_close = lib_sym(m, "psp2i_h264_close");
    CHECK(h_api && h_open && h_decode && h_close, "the DLL lacks the H.264 exports");
    if (!h_api || !h_open || !h_decode || !h_close) return 1;
    CHECK(h_api() == 1, "interface version %d, expected 1", h_api());

    /* access units: parameter sets with the first picture, as in a movie */
    static stream au[3];
    sps(&au[0]); pps(&au[0]); idr(&au[0], 0, 1);
    p_skip(&au[1], 1);
    idr(&au[2], 1, 2);
    static const expect want[3] = { { 1, 9000 }, { 1, 12003 }, { 2, 15006 } };

    for (int round = 0; round < 2; round++) {      /* twice: a second decoder must work the same */
        void *d = h_open();
        CHECK(d != NULL, "open failed");
        if (!d) return 1;
        int got_n = 0;
        for (int i = 0; i <= 3; i++) {
            for (;;) {
                const uint8_t *pl[3] = { 0 };
                int st[3] = { 0 }, w = 0, h = 0;
                int64_t pts = -1;
                const int r = i < 3 ? h_decode(d, au[i].buf, au[i].len, want[i].pts, pl, st, &w, &h, &pts)
                                    : h_decode(d, NULL, 0, 0, pl, st, &w, &h, &pts);
                CHECK(r >= 0, "access unit %d: decode returned %d", i, r);
                if (r != 1) break;
                CHECK(got_n < 3, "more pictures than access units");
                if (got_n >= 3) break;
                const expect *e = &want[got_n];
                CHECK(w == W && h == H, "picture %d is %dx%d, expected %dx%d", got_n, w, h, W, H);
                CHECK(pts == e->pts, "picture %d has pts %lld, expected %lld", got_n, (long long)pts, (long long)e->pts);
                CHECK(st[0] >= W && st[1] >= W / 2 && st[2] >= W / 2, "picture %d strides %d %d %d", got_n, st[0], st[1], st[2]);
                CHECK(w == W && h == H && same_picture(e->seed, pl, st), "picture %d differs from its samples", got_n);
                if (round == 0) printf("picture %d (pts %lld) handed out by %s\n", got_n, (long long)pts, i < 3 ? "its access unit" : "draining");
                got_n++;
                if (i < 3) break;                   /* one picture per access unit at most */
            }
        }
        CHECK(got_n == 3, "%d pictures decoded, expected 3", got_n);
        h_close(d);
    }

    /* not a stream: no picture, no crash, and the decoder still works afterwards */
    {
        void *d = h_open();
        static uint8_t junk[4096];
        for (int i = 0; i < (int)sizeof junk; i++) junk[i] = (uint8_t)(i * 151 + 7);
        junk[0] = 0; junk[1] = 0; junk[2] = 1; junk[3] = 0x65;    /* an IDR slice without parameter sets */
        const uint8_t *pl[3]; int st[3], w, h; int64_t pts;
        const int r = h_decode(d, junk, (int)sizeof junk, 1, pl, st, &w, &h, &pts);
        CHECK(r == 0, "junk: decode returned %d, expected 0", r);
        CHECK(h_decode(d, NULL, -1, 0, pl, st, &w, &h, &pts) < 0, "a negative size is refused");
        int ok = 0;
        for (int i = 0; i <= 3 && !ok; i++) {
            int r2 = i < 3 ? h_decode(d, au[i].buf, au[i].len, want[i].pts, pl, st, &w, &h, &pts)
                           : h_decode(d, NULL, 0, 0, pl, st, &w, &h, &pts);
            if (r2 == 1) ok = (w == W && h == H && pts == want[0].pts && same_picture(1, pl, st));
        }
        CHECK(ok, "after junk, the stream still decodes");
        h_close(d);
    }

    printf("test_h264: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
