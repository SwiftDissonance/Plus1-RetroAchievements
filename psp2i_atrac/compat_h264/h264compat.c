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
/* psp2i_atrac: this project's own stand-ins for the parts of FFmpeg's framework
 * that FFmpeg's H.264 decoder uses and that the DLL does not take from FFmpeg
 * itself. Not FFmpeg code: written for this DLL against FFmpeg's own headers
 * (which the H.264 half is compiled with), with only the behaviour the decoder
 * needs from them:
 *
 *  - memory: the resizing calls (the plain ones are in compat/ffcompat.c);
 *  - logging: av_log_once and the class name (av_log is in compat/ffcompat.c);
 *  - frames: allocate, reference, unreference, copy properties, side data;
 *  - decoding without FFmpeg's decode.c and threads: buffers for decoded
 *    pictures, the pixel format choice, the frame-thread calls (one thread:
 *    nothing to wait for), the sample aspect ratio, colouring a frame;
 *  - metadata, timecodes and packet side data: the DLL hands out pictures
 *    only, so these are accepted and dropped;
 *  - three string helpers FFmpeg's pixel format tables use. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#  include <malloc.h>
#endif

#include "libavutil/avstring.h"
#include "libavutil/buffer.h"
#include "libavutil/dict.h"
#include "libavutil/frame.h"
#include "libavutil/imgutils.h"
#include "libavutil/intreadwrite.h"
#include "libavutil/log.h"
#include "libavutil/mem.h"
#include "libavutil/pixdesc.h"
#include "libavutil/timecode.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/internal.h"
#include "libavcodec/packet.h"
#include "libavcodec/thread.h"
#include "libavcodec/threadframe.h"

#include "h264compat.h"

/* ---- memory (64-byte aligned like compat/ffcompat.c's av_malloc, which these pair with) ---- */

#define ALIGN 64
#define MAX_ALLOC ((size_t)INT_MAX)

void *av_realloc(void *ptr, size_t size) {
    if (size > MAX_ALLOC) return NULL;
    if (!size) size = 1;
#ifdef _WIN32
    return _aligned_realloc(ptr, size, ALIGN);
#else
    return realloc(ptr, size);
#endif
}

void *av_realloc_array(void *ptr, size_t nmemb, size_t size) {
    if (size && nmemb > MAX_ALLOC / size) return NULL;
    return av_realloc(ptr, nmemb * size);
}

/* *ptr resized to nmemb * size; on failure it is freed and set to NULL */
int av_reallocp_array(void *ptr, size_t nmemb, size_t size) {
    void *p;
    memcpy(&p, ptr, sizeof p);
    void *r = (size && nmemb > MAX_ALLOC / size) ? NULL : av_realloc(p, nmemb * size);
    if (!r && nmemb && size) {
        av_free(p);
        p = NULL;
        memcpy(ptr, &p, sizeof p);
        return AVERROR(ENOMEM);
    }
    memcpy(ptr, &r, sizeof r);
    return 0;
}

/* a little more than asked for, so growing step by step does not reallocate every time */
static size_t grow(size_t min_size) {
    const size_t more = min_size + min_size / 16 + 32;
    return more > min_size ? more : min_size;
}

void *av_fast_realloc(void *ptr, unsigned int *size, size_t min_size) {
    if (min_size <= *size) return ptr;
    min_size = grow(min_size);
    if (min_size > UINT_MAX) min_size = UINT_MAX;
    void *r = av_realloc(ptr, min_size);
    *size = r ? (unsigned int)min_size : 0;
    return r;
}

static void fast_malloc(void *ptr, unsigned int *size, size_t min_size, int zero) {
    void *p;
    memcpy(&p, ptr, sizeof p);
    if (min_size <= *size && p) return;
    min_size = grow(min_size);
    if (min_size > MAX_ALLOC) min_size = MAX_ALLOC;
    av_free(p);
    p = zero ? av_mallocz(min_size) : av_malloc(min_size);
    memcpy(ptr, &p, sizeof p);
    *size = p ? (unsigned int)min_size : 0;
}
void av_fast_malloc(void *ptr, unsigned int *size, size_t min_size) { fast_malloc(ptr, size, min_size, 0); }
void av_fast_mallocz(void *ptr, unsigned int *size, size_t min_size) { fast_malloc(ptr, size, min_size, 1); }

/* copies cnt bytes to dst from back bytes before it, byte by byte, so the copy may overlap
 * (and so repeats a pattern when back < cnt) */
void av_memcpy_backptr(uint8_t *dst, int back, int cnt) {
    if (back <= 0) return;
    const uint8_t *src = dst - back;
    for (int i = 0; i < cnt; i++) dst[i] = src[i];
}

/* ---- logging -------------------------------------------------------------------------------- */

void av_log_once(void *avcl, int initial_level, int subsequent_level, int *state, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    av_vlog(avcl, *state ? subsequent_level : initial_level, fmt, ap);
    va_end(ap);
    *state = 1;
}

const char *av_default_item_name(void *ctx) {
    const AVClass *c = ctx ? *(const AVClass **)ctx : NULL;
    return c && c->class_name ? c->class_name : "NULL";
}

/* ---- strings ---------------------------------------------------------------------------------- */

int av_strstart(const char *str, const char *pfx, const char **ptr) {
    size_t n = strlen(pfx);
    if (strncmp(str, pfx, n)) return 0;
    if (ptr) *ptr = str + n;
    return 1;
}

size_t av_strlcpy(char *dst, const char *src, size_t size) {
    size_t n = strlen(src);
    if (size) {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(dst, src, c);
        dst[c] = 0;
    }
    return n;
}

/* 1 if name is one of the comma-separated names (case-insensitive) */
int av_match_name(const char *name, const char *names) {
    if (!name || !names) return 0;
    const size_t n = strlen(name);
    for (const char *p = names; *p;) {
        const char *e = strchr(p, ',');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == n) {
            size_t i = 0;
            while (i < n && av_tolower(p[i]) == av_tolower(name[i])) i++;
            if (i == n) return 1;
        }
        if (!e) break;
        p = e + 1;
    }
    return 0;
}

char av_get_picture_type_char(enum AVPictureType t) {
    switch (t) {
    case AV_PICTURE_TYPE_I:  return 'I';
    case AV_PICTURE_TYPE_P:  return 'P';
    case AV_PICTURE_TYPE_B:  return 'B';
    case AV_PICTURE_TYPE_S:  return 'S';
    case AV_PICTURE_TYPE_SI: return 'i';
    case AV_PICTURE_TYPE_SP: return 'p';
    case AV_PICTURE_TYPE_BI: return 'b';
    default:                 return '?';
    }
}

/* ---- metadata, timecodes, packet side data: dropped (the DLL hands out pictures only) ------- */

int av_dict_set(AVDictionary **pm, const char *key, const char *value, int flags) {
    (void)pm;
    if (flags & AV_DICT_DONT_STRDUP_KEY) av_free((void *)key);
    if (flags & AV_DICT_DONT_STRDUP_VAL) av_free((void *)value);
    return 0;
}

uint32_t av_timecode_get_smpte(AVRational rate, int drop, int hh, int mm, int ss, int ff) {
    (void)rate; (void)drop; (void)hh; (void)mm; (void)ss; (void)ff;
    return 0;
}

char *av_timecode_make_smpte_tc_string2(char *buf, AVRational rate, uint32_t tcsmpte, int prevent_df, int skip_field) {
    (void)rate; (void)tcsmpte; (void)prevent_df; (void)skip_field;
    buf[0] = 0;
    return buf;
}

uint8_t *av_packet_get_side_data(const AVPacket *pkt, enum AVPacketSideDataType type, size_t *size) {
    (void)pkt; (void)type;
    if (size) *size = 0;
    return NULL;
}

/* ---- frames ------------------------------------------------------------------------------------ */

/* a frame's state after av_frame_alloc / av_frame_unref */
static void frame_defaults(AVFrame *f) {
    memset(f, 0, sizeof *f);
    f->pts = f->pkt_dts = f->best_effort_timestamp = AV_NOPTS_VALUE;
    f->pkt_pos = -1;
    f->pkt_size = -1;
    f->key_frame = 1;
    f->sample_aspect_ratio = (AVRational){ 0, 1 };
    f->time_base = (AVRational){ 0, 1 };
    f->format = -1;
    f->extended_data = f->data;
    f->color_primaries = AVCOL_PRI_UNSPECIFIED;
    f->color_trc = AVCOL_TRC_UNSPECIFIED;
    f->colorspace = AVCOL_SPC_UNSPECIFIED;
    f->color_range = AVCOL_RANGE_UNSPECIFIED;
    f->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
}

AVFrame *av_frame_alloc(void) {
    AVFrame *f = (AVFrame *)av_malloc(sizeof *f);
    if (f) frame_defaults(f);
    return f;
}

static void side_data_free_all(AVFrame *f) {
    for (int i = 0; i < f->nb_side_data; i++) {
        av_buffer_unref(&f->side_data[i]->buf);
        av_freep(&f->side_data[i]);
    }
    av_freep(&f->side_data);
    f->nb_side_data = 0;
}

void av_frame_unref(AVFrame *f) {
    if (!f) return;
    side_data_free_all(f);
    for (int i = 0; i < AV_NUM_DATA_POINTERS; i++) av_buffer_unref(&f->buf[i]);
    for (int i = 0; i < f->nb_extended_buf; i++) av_buffer_unref(&f->extended_buf[i]);
    av_freep(&f->extended_buf);
    av_buffer_unref(&f->hw_frames_ctx);
    av_buffer_unref(&f->opaque_ref);
    av_buffer_unref(&f->private_ref);
    if (f->extended_data != f->data) av_freep(&f->extended_data);
    frame_defaults(f);
}

void av_frame_free(AVFrame **f) {
    if (!f || !*f) return;
    av_frame_unref(*f);
    av_freep(f);
}

AVFrameSideData *av_frame_new_side_data_from_buf(AVFrame *f, enum AVFrameSideDataType type, AVBufferRef *buf) {
    if (!buf) return NULL;
    AVFrameSideData **list = (AVFrameSideData **)av_realloc_array(f->side_data, f->nb_side_data + 1, sizeof *list);
    if (!list) return NULL;
    f->side_data = list;
    AVFrameSideData *sd = (AVFrameSideData *)av_mallocz(sizeof *sd);
    if (!sd) return NULL;
    sd->type = type;
    sd->buf = buf;
    sd->data = buf->data;
    sd->size = buf->size;
    f->side_data[f->nb_side_data++] = sd;
    return sd;
}

AVFrameSideData *av_frame_new_side_data(AVFrame *f, enum AVFrameSideDataType type, size_t size) {
    AVBufferRef *buf = av_buffer_alloc(size);
    AVFrameSideData *sd = av_frame_new_side_data_from_buf(f, type, buf);
    if (!sd) av_buffer_unref(&buf);
    return sd;
}

AVFrameSideData *av_frame_get_side_data(const AVFrame *f, enum AVFrameSideDataType type) {
    for (int i = 0; i < f->nb_side_data; i++)
        if (f->side_data[i]->type == type) return f->side_data[i];
    return NULL;
}

void av_frame_remove_side_data(AVFrame *f, enum AVFrameSideDataType type) {
    for (int i = f->nb_side_data - 1; i >= 0; i--) {
        AVFrameSideData *sd = f->side_data[i];
        if (sd->type != type) continue;
        av_buffer_unref(&sd->buf);
        av_free(sd);
        f->side_data[i] = f->side_data[--f->nb_side_data];
    }
}

/* Everything but the picture itself (data, sizes, format, buffers), side data as new references.
 * Metadata is not kept (see av_dict_set). */
int av_frame_copy_props(AVFrame *dst, const AVFrame *src) {
    AVFrame keep = *dst;
    *dst = *src;
    memcpy(dst->data, keep.data, sizeof dst->data);
    memcpy(dst->linesize, keep.linesize, sizeof dst->linesize);
    memcpy(dst->buf, keep.buf, sizeof dst->buf);
    dst->extended_data = keep.extended_data == keep.data ? dst->data : keep.extended_data;
    dst->extended_buf = keep.extended_buf;
    dst->nb_extended_buf = keep.nb_extended_buf;
    dst->width = keep.width;
    dst->height = keep.height;
    dst->format = keep.format;
    dst->nb_samples = keep.nb_samples;
    dst->ch_layout = keep.ch_layout;
    dst->hw_frames_ctx = keep.hw_frames_ctx;
    dst->metadata = NULL;
    dst->private_ref = NULL;
    dst->side_data = keep.side_data;
    dst->nb_side_data = keep.nb_side_data;
    side_data_free_all(dst);
    dst->opaque_ref = NULL;
    av_buffer_unref(&keep.opaque_ref);
    av_buffer_unref(&keep.private_ref);
    for (int i = 0; i < src->nb_side_data; i++) {
        const AVFrameSideData *s = src->side_data[i];
        AVBufferRef *ref = av_buffer_ref(s->buf);
        AVFrameSideData *d = av_frame_new_side_data_from_buf(dst, s->type, ref);
        if (!d) { av_buffer_unref(&ref); side_data_free_all(dst); return AVERROR(ENOMEM); }
        d->data = s->data;
        d->size = s->size;
    }
    if (src->opaque_ref && !(dst->opaque_ref = av_buffer_ref(src->opaque_ref))) return AVERROR(ENOMEM);
    return 0;
}

/* dst (empty) becomes a new reference to src's picture, with its properties */
int av_frame_ref(AVFrame *dst, const AVFrame *src) {
    if (src->nb_extended_buf || src->hw_frames_ctx || !src->buf[0]) return AVERROR(EINVAL);
    dst->format = src->format;
    dst->width = src->width;
    dst->height = src->height;
    int ret = av_frame_copy_props(dst, src);
    if (ret < 0) { av_frame_unref(dst); return ret; }
    for (int i = 0; i < AV_NUM_DATA_POINTERS; i++) {
        if (!src->buf[i]) continue;
        if (!(dst->buf[i] = av_buffer_ref(src->buf[i]))) { av_frame_unref(dst); return AVERROR(ENOMEM); }
    }
    memcpy(dst->data, src->data, sizeof dst->data);
    memcpy(dst->linesize, src->linesize, sizeof dst->linesize);
    dst->extended_data = dst->data;
    return 0;
}

/* ---- decoding without FFmpeg's decode.c ---------------------------------------------------- */

#define STRIDE 64          /* line alignment of decoded pictures */

/* The decoder's picture buffers: one buffer per plane, each line STRIDE-aligned, the
 * picture's coded size (the decoder writes whole macroblocks) plus a margin below
 * for motion compensation reading one line too far. Properties from the packet being
 * decoded (h264_export.c keeps it in avctx->opaque). */
int ff_thread_get_buffer(AVCodecContext *avctx, AVFrame *f, int flags) {
    (void)flags;
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(avctx->pix_fmt);
    if (!d || (d->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM)))
        return AVERROR(EINVAL);
    const int w = FFMAX(avctx->width, avctx->coded_width), h = FFMAX(avctx->height, avctx->coded_height);
    if (w <= 0 || h <= 0 || av_image_check_size2(w, h, INT64_MAX, avctx->pix_fmt, 0, avctx) < 0)
        return AVERROR(EINVAL);
    const int aw = FFALIGN(w, 32), ah = FFALIGN(h, 32) + 2;
    int linesize[4];
    int ret = av_image_fill_linesizes(linesize, avctx->pix_fmt, aw);
    if (ret < 0) return ret;
    f->format = avctx->pix_fmt;
    f->width = w;                         /* the coded size: the decoder sets the cropping */
    f->height = h;
    const int planes = av_pix_fmt_count_planes(avctx->pix_fmt);
    for (int p = 0; p < planes; p++) {
        const int ph = (p == 1 || p == 2) ? AV_CEIL_RSHIFT(ah, d->log2_chroma_h) : ah;
        f->linesize[p] = FFALIGN(linesize[p], STRIDE);
        f->buf[p] = av_buffer_alloc((size_t)f->linesize[p] * ph + STRIDE);
        if (!f->buf[p]) { av_frame_unref(f); return AVERROR(ENOMEM); }
        f->data[p] = f->buf[p]->data;
    }
    f->extended_data = f->data;
    const psp2i_h264_packet *pk = (const psp2i_h264_packet *)avctx->opaque;
    f->pts = pk ? pk->pts : AV_NOPTS_VALUE;
    f->pkt_dts = AV_NOPTS_VALUE;
    f->reordered_opaque = avctx->reordered_opaque;
    f->sample_aspect_ratio = avctx->sample_aspect_ratio;
    f->color_primaries = avctx->color_primaries;
    f->color_trc = avctx->color_trc;
    f->colorspace = avctx->colorspace;
    f->color_range = avctx->color_range;
    f->chroma_location = avctx->chroma_sample_location;
    return 0;
}

void ff_thread_release_buffer(AVCodecContext *avctx, AVFrame *f) {
    (void)avctx;
    if (f) av_frame_unref(f);
}

int ff_thread_get_ext_buffer(AVCodecContext *avctx, ThreadFrame *f, int flags) {
    f->owner[0] = f->owner[1] = avctx;
    return ff_thread_get_buffer(avctx, f->f, flags);
}

void ff_thread_release_ext_buffer(AVCodecContext *avctx, ThreadFrame *f) {
    (void)avctx;
    f->owner[0] = f->owner[1] = NULL;
    av_buffer_unref(&f->progress);
    if (f->f) av_frame_unref(f->f);
}

int ff_thread_ref_frame(ThreadFrame *dst, const ThreadFrame *src) {
    dst->owner[0] = src->owner[0];
    dst->owner[1] = src->owner[1];
    int ret = av_frame_ref(dst->f, src->f);
    if (ret < 0) return ret;
    if (src->progress && !(dst->progress = av_buffer_ref(src->progress))) {
        ff_thread_release_ext_buffer(dst->owner[0], dst);
        return AVERROR(ENOMEM);
    }
    return 0;
}

/* one thread: every frame is complete before the next starts */
void ff_thread_report_progress(ThreadFrame *f, int progress, int field) { (void)f; (void)progress; (void)field; }
void ff_thread_await_progress(ThreadFrame *f, int progress, int field) { (void)f; (void)progress; (void)field; }
void ff_thread_finish_setup(AVCodecContext *avctx) { (void)avctx; }
int ff_thread_can_start_frame(AVCodecContext *avctx) { (void)avctx; return 1; }

/* the first format in the decoder's list that is not a hardware one */
enum AVPixelFormat ff_thread_get_format(AVCodecContext *avctx, const enum AVPixelFormat *fmt) {
    (void)avctx;
    for (; *fmt != AV_PIX_FMT_NONE; fmt++) {
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(*fmt);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *fmt;
    }
    return AV_PIX_FMT_NONE;
}

int ff_set_sar(AVCodecContext *avctx, AVRational sar) {
    int ret = av_image_check_sar(avctx->width, avctx->height, sar);
    if (ret < 0) {
        av_log(avctx, AV_LOG_WARNING, "ignoring invalid SAR: %d/%d\n", sar.num, sar.den);
        avctx->sample_aspect_ratio = (AVRational){ 0, 1 };
        return ret;
    }
    avctx->sample_aspect_ratio = sar;
    return 0;
}

/* fills every plane of a decoded picture with one value per plane (c[plane]) */
void ff_color_frame(AVFrame *f, const int c[4]) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(f->format);
    if (!desc) return;
    const int bytes = desc->comp[0].depth > 8 ? 2 : 1;
    const int planes = av_pix_fmt_count_planes(f->format);
    for (int p = 0; p < planes && p < 4; p++) {
        const int chroma = (p == 1 || p == 2);
        const int w = chroma ? AV_CEIL_RSHIFT(f->width, desc->log2_chroma_w) : f->width;
        const int h = chroma ? AV_CEIL_RSHIFT(f->height, desc->log2_chroma_h) : f->height;
        for (int y = 0; y < h; y++) {
            uint8_t *row = f->data[p] + (ptrdiff_t)y * f->linesize[p];
            if (bytes == 1) memset(row, c[p], w);
            else for (int x = 0; x < w; x++) AV_WN16(row + 2 * x, c[p]);
        }
    }
}

/* slices in turn, in this thread */
int psp2i_h264_execute(AVCodecContext *c, int (*func)(AVCodecContext *c2, void *arg), void *arg, int *ret, int count, int size) {
    for (int i = 0; i < count; i++) {
        const int r = func(c, (char *)arg + (size_t)i * size);
        if (ret) ret[i] = r;
    }
    return 0;
}
