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
/* psp2i_atrac.dll's H.264 interface (this project's own code): opens FFmpeg's
 * H.264 decoder and decodes one access unit (Annex B, start codes) per call
 * into 8-bit 4:2:0 YCbCr planes. Programs load these by name, like the ATRAC
 * ones in at3_export.c; psp2i_h264_api() is the interface version.
 *
 *   void *psp2i_h264_open(void);
 *   int   psp2i_h264_decode(void *ctx, const uint8_t *au, int size, int64_t pts,
 *                           const uint8_t *planes[3], int strides[3],
 *                           int *width, int *height, int64_t *out_pts);
 *   void  psp2i_h264_close(void *ctx);
 *
 * decode: au = NULL (or size 0) drains the pictures the decoder still holds
 * (it keeps some back to put them in display order). Returns 1 with a picture
 * (planes Y, Cb, Cr, their line strides, the picture's size and the pts of the
 * access unit it came from), 0 with none yet, < 0 on an error the stream does
 * not recover from. The planes stay valid until the next decode or close. */
#include <stdlib.h>
#include <string.h>

#include "libavutil/frame.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/codec_internal.h"
#include "libavcodec/internal.h"

#include "h264compat.h"

#ifdef _WIN32
#  define H264_EXPORT __declspec(dllexport)
#else
#  define H264_EXPORT __attribute__((visibility("default")))
#endif

extern const FFCodec ff_h264_decoder;

typedef struct {
    AVCodecContext avctx;
    AVCodecInternal internal;
    psp2i_h264_packet pk;
    AVFrame *out;                         /* the picture handed out last */
    uint8_t *buf;                         /* the access unit, padded with zeros for the bit reader */
    size_t buf_size;
    int draining;
} h264_dec;

/* The decoder's own options at their defaults (what av_opt_set_defaults does for them). */
static int set_option_defaults(void *priv, const AVClass *cls) {
    *(const AVClass **)priv = cls;
    for (const AVOption *o = cls && cls->option ? cls->option : NULL; o && o->name; o++) {
        if (o->type == AV_OPT_TYPE_INT || o->type == AV_OPT_TYPE_BOOL)
            *(int *)((uint8_t *)priv + o->offset) = (int)o->default_val.i64;
        else
            return AVERROR(EINVAL);           /* none other in this decoder */
    }
    return 0;
}

static void dec_free(h264_dec *d) {
    if (d->avctx.priv_data && ff_h264_decoder.close) ff_h264_decoder.close(&d->avctx);
    av_freep(&d->avctx.priv_data);
    av_frame_free(&d->out);
    av_freep(&d->buf);
    free(d);
}

H264_EXPORT int psp2i_h264_api(void) { return 1; }

H264_EXPORT void *psp2i_h264_open(void) {
    h264_dec *d = (h264_dec *)calloc(1, sizeof *d);
    if (!d) return NULL;
    AVCodecContext *c = &d->avctx;
    /* the codec context's defaults that the decoder reads (FFmpeg's options table) */
    c->codec_type = AVMEDIA_TYPE_VIDEO;
    c->codec_id = AV_CODEC_ID_H264;
    c->codec = &ff_h264_decoder.p;
    c->internal = &d->internal;
    c->opaque = &d->pk;
    c->execute = psp2i_h264_execute;
    c->thread_count = 1;
    c->time_base = c->pkt_timebase = c->framerate = (AVRational){ 0, 1 };
    c->sample_aspect_ratio = (AVRational){ 0, 1 };
    c->ticks_per_frame = 1;
    c->pix_fmt = AV_PIX_FMT_NONE;
    c->sw_pix_fmt = AV_PIX_FMT_NONE;
    c->profile = FF_PROFILE_UNKNOWN;
    c->level = FF_LEVEL_UNKNOWN;
    c->refs = 1;
    c->workaround_bugs = FF_BUG_AUTODETECT;
    c->err_recognition = 0;
    c->skip_frame = c->skip_idct = c->skip_loop_filter = AVDISCARD_DEFAULT;
    c->color_primaries = AVCOL_PRI_UNSPECIFIED;
    c->color_trc = AVCOL_TRC_UNSPECIFIED;
    c->colorspace = AVCOL_SPC_UNSPECIFIED;
    c->color_range = AVCOL_RANGE_UNSPECIFIED;
    c->chroma_sample_location = AVCHROMA_LOC_UNSPECIFIED;
    d->pk.pts = AV_NOPTS_VALUE;
    d->out = av_frame_alloc();
    c->priv_data = av_mallocz(ff_h264_decoder.priv_data_size);
    if (!d->out || !c->priv_data || set_option_defaults(c->priv_data, ff_h264_decoder.p.priv_class) < 0) {
        av_freep(&c->priv_data);
        dec_free(d);
        return NULL;
    }
    if (ff_h264_decoder.init(c) < 0) {
        /* a failed init is undone by close only when the decoder says so (FF_CODEC_CAP_INIT_CLEANUP) */
        if (!(ff_h264_decoder.caps_internal & FF_CODEC_CAP_INIT_CLEANUP)) av_freep(&c->priv_data);
        dec_free(d);
        return NULL;
    }
    return d;
}

H264_EXPORT void psp2i_h264_close(void *ctx) {
    if (ctx) dec_free((h264_dec *)ctx);
}

/* Hands out d->out if it is an 8-bit 4:2:0 picture, cropped as the stream asks. */
static int hand_out(h264_dec *d, const uint8_t *planes[3], int strides[3], int *width, int *height, int64_t *out_pts) {
    AVFrame *f = d->out;
    if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) {
        av_log(&d->avctx, AV_LOG_ERROR, "h264: pictures in %s are not supported\n",
               av_get_pix_fmt_name((enum AVPixelFormat)f->format));
        return AVERROR_PATCHWELCOME;
    }
    const int left = (int)f->crop_left & ~1, top = (int)f->crop_top & ~1;   /* whole chroma samples */
    const int w = f->width - (int)f->crop_left - (int)f->crop_right;
    const int h = f->height - (int)f->crop_top - (int)f->crop_bottom;
    if (w <= 0 || h <= 0) return AVERROR_INVALIDDATA;
    for (int p = 0; p < 3; p++) {
        const int sh = p ? 1 : 0;
        planes[p] = f->data[p] + (ptrdiff_t)(top >> sh) * f->linesize[p] + (left >> sh);
        strides[p] = f->linesize[p];
    }
    *width = w;
    *height = h;
    *out_pts = f->pts;
    return 1;
}

H264_EXPORT int psp2i_h264_decode(void *ctx, const uint8_t *au, int size, int64_t pts,
                                  const uint8_t *planes[3], int strides[3],
                                  int *width, int *height, int64_t *out_pts) {
    h264_dec *d = (h264_dec *)ctx;
    if (!d || !planes || !strides || !width || !height || !out_pts) return AVERROR(EINVAL);
    if (size < 0 || (size > 0 && !au)) return AVERROR(EINVAL);
    av_frame_unref(d->out);
    AVPacket pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.pts = pkt.dts = AV_NOPTS_VALUE;
    pkt.pos = -1;
    if (au && size > 0) {
        const size_t need = (size_t)size + AV_INPUT_BUFFER_PADDING_SIZE;
        if (need > d->buf_size) {
            av_freep(&d->buf);
            d->buf_size = 0;
            if (!(d->buf = (uint8_t *)av_malloc(need))) return AVERROR(ENOMEM);
            d->buf_size = need;
        }
        memcpy(d->buf, au, size);
        memset(d->buf + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        pkt.data = d->buf;
        pkt.size = size;
        pkt.pts = pts;
        d->pk.pts = pts;
        d->draining = 0;
    } else {
        d->draining = 1;                  /* an empty packet: the decoder hands out what it holds */
    }
    int got = 0;
    int consumed = 0;
    do {
        AVPacket part = pkt;
        part.data = pkt.data ? pkt.data + consumed : NULL;
        part.size = pkt.size - consumed;
        const int rc = ff_h264_decoder.cb.decode(&d->avctx, d->out, &got, &part);
        if (rc < 0) {
            av_frame_unref(d->out);
            /* a damaged access unit: no picture from it, the stream goes on */
            return rc == AVERROR(ENOMEM) ? rc : 0;
        }
        if (got || rc == 0) break;
        consumed += rc;
    } while (consumed < pkt.size);
    if (got) d->avctx.frame_number++;
    if (!got || (d->out->flags & AV_FRAME_FLAG_DISCARD)) {
        av_frame_unref(d->out);
        return 0;
    }
    return hand_out(d, planes, strides, width, height, out_pts);
}
