/* Movies: the H.264 video of the game's PSMF movies, decoded by FFmpeg's H.264
 * decoder in psp2i_atrac.dll (LGPL, loaded by name at run time like the ATRAC
 * decoder in atrac_at3.c; its interface is psp2i_atrac/h264_export.c). */
#include "video_h264.h"

#include <psprecomp/hle.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(__unix__)
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define H264_LIB "psp2i_atrac.dll"
#else
#include <dlfcn.h>
#define H264_LIB "libpsp2i_atrac.so"
#endif

static struct {
    int   (*api)(void);
    void *(*open)(void);
    int   (*decode)(void *ctx, const uint8_t *au, int size, int64_t pts,
                    const uint8_t *planes[3], int strides[3], int *width, int *height, int64_t *out_pts);
    void  (*close)(void *ctx);
} V;

static void *dec_open(void) { return V.open(); }

/* 1 with a picture in *out, 0 with none yet, < 0 when the decoder gave up */
static int dec_decode(void *ctx, const uint8_t *au, int size, int64_t pts, psp_video_frame *out) {
    const uint8_t *pl[3] = { NULL, NULL, NULL };
    int st[3] = { 0, 0, 0 }, w = 0, h = 0;
    int64_t opts = 0;
    const int r = V.decode(ctx, au, au ? size : 0, pts, pl, st, &w, &h, &opts);
    if (r != 1) return r < 0 ? -1 : 0;
    out->width = w;
    out->height = h;
    out->y = pl[0];
    out->u = pl[1];
    out->v = pl[2];
    out->ystride = st[0];
    out->uvstride = st[1];
    out->pts = opts;
    return 1;
}

static void dec_close(void *ctx) { V.close(ctx); }

static const psp_video_codec CODEC = { "psp2i_atrac (FFmpeg H.264, LGPL)", dec_open, dec_decode, dec_close };

#ifdef _WIN32
static void *lib_open(const char *dir) {
    char path[900];
    snprintf(path, sizeof path, "%s\\" H264_LIB, dir);
    return (void *)LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}
static void *lib_sym(void *m, const char *name) { return (void *)GetProcAddress((HMODULE)m, name); }
static void lib_close(void *m) { FreeLibrary((HMODULE)m); }
#else
static void *lib_open(const char *dir) {
    char path[900];
    snprintf(path, sizeof path, "%s/" H264_LIB, dir ? dir : ".");
    void *m = dir ? dlopen(path, RTLD_NOW) : NULL;
    return m ? m : dlopen(H264_LIB, RTLD_NOW);
}
static void *lib_sym(void *m, const char *name) { return dlsym(m, name); }
static void lib_close(void *m) { dlclose(m); }
#endif

int video_h264_init(const char *exedir) {
    void *m = lib_open(exedir);
    if (!m) { fprintf(stderr, "video: " H264_LIB " not found next to the exe; movies are black\n"); return -1; }
    *(void **)&V.api    = lib_sym(m, "psp2i_h264_api");
    *(void **)&V.open   = lib_sym(m, "psp2i_h264_open");
    *(void **)&V.decode = lib_sym(m, "psp2i_h264_decode");
    *(void **)&V.close  = lib_sym(m, "psp2i_h264_close");
    if (!V.api || !V.open || !V.decode || !V.close || V.api() != 1) {
        fprintf(stderr, "video: " H264_LIB " has no H.264 decoder of this version; movies are black\n");
        lib_close(m);
        return -1;
    }
    psp_mpeg_set_video_codec(&CODEC);
    fprintf(stderr, "video: movies decoded by " H264_LIB " (FFmpeg's H.264 decoder)\n");
    return 0;
}

#else
int video_h264_init(const char *exedir) {
    (void)exedir;
    fprintf(stderr, "video: no H.264 decoder on this system; movies are black\n");
    return -1;
}
#endif
