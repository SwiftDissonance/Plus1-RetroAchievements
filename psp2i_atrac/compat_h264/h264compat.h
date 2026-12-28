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
/* psp2i_atrac: what compat_h264/h264compat.c and h264_export.c share (our own file). */
#ifndef PSP2I_H264COMPAT_H
#define PSP2I_H264COMPAT_H

#include <stdint.h>

struct AVCodecContext;

/* The packet being decoded, which h264_export.c points avctx->opaque at:
 * ff_thread_get_buffer gives each new picture its time stamp. */
typedef struct psp2i_h264_packet { int64_t pts; } psp2i_h264_packet;

/* AVCodecContext.execute: runs the decoder's slices one after another in this thread. */
int psp2i_h264_execute(struct AVCodecContext *c, int (*func)(struct AVCodecContext *c2, void *arg),
                       void *arg, int *ret, int count, int size);

#endif
