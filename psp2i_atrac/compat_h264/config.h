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
 */
/* psp2i_atrac: this project's build configuration for FFmpeg's H.264 decoder
 * sources and the FFmpeg utility files they use (our own file, standing in for
 * the config.h FFmpeg's configure script writes). Plain C only: no assembly,
 * no architecture-specific code, no threads, no hardware decoding. Every
 * switch those files test is set here. */
#ifndef PSP2I_FF_H264_CONFIG_H
#define PSP2I_FF_H264_CONFIG_H

#define FFMPEG_CONFIGURATION "psp2i_atrac"
#define FFMPEG_LICENSE "LGPL version 2.1 or later"
#define CONFIG_THIS_YEAR 2023
#define SLIBSUF ".dll"

/* no architecture-specific code */
#define ARCH_AARCH64     0
#define ARCH_ARM         0
#define ARCH_AVR32       0
#define ARCH_LOONGARCH   0
#define ARCH_LOONGARCH64 0
#define ARCH_MIPS        0
#define ARCH_PPC         0
#define ARCH_SH4         0
#define ARCH_TOMI        0
#define ARCH_X86         0
#define ARCH_X86_32      0
#define ARCH_X86_64      0
#define HAVE_INLINE_ASM  0
#define HAVE_X86ASM      0
#define HAVE_MMX         0
#define HAVE_NEON        0
#define HAVE_MIPSFPU     0
#define HAVE_FAST_64BIT  0
#define HAVE_FAST_CLZ    0
#define HAVE_SIMD_ALIGN_16 1
#define HAVE_SIMD_ALIGN_32 0
#define HAVE_SIMD_ALIGN_64 0
#define HAVE_LOCAL_ALIGNED 1

/* the systems this DLL is built for: little-endian, a C99 maths library */
#define HAVE_BIGENDIAN      0
#define HAVE_FAST_UNALIGNED 0
#define HAVE_ATAN2F 1
#define HAVE_ATANF  1
#define HAVE_CBRT   1
#define HAVE_CBRTF  1
#define HAVE_COPYSIGN 1
#define HAVE_COSF   1
#define HAVE_ERF    1
#define HAVE_EXP2   1
#define HAVE_EXP2F  1
#define HAVE_EXPF   1
#define HAVE_HYPOT  1
#define HAVE_ISFINITE 1
#define HAVE_ISINF  1
#define HAVE_ISNAN  1
#define HAVE_LDEXPF 1
#define HAVE_LLRINT 1
#define HAVE_LLRINTF 1
#define HAVE_LOG10F 1
#define HAVE_LOG2   1
#define HAVE_LOG2F  1
#define HAVE_LRINT  1
#define HAVE_LRINTF 1
#define HAVE_POWF   1
#define HAVE_RINT   1
#define HAVE_ROUND  1
#define HAVE_ROUNDF 1
#define HAVE_SINF   1
#define HAVE_TRUNC  1
#define HAVE_TRUNCF 1
#define HAVE_LIBC_MSVCRT 0
#define HAVE_STRERROR_R  0
#define HAVE_GETHRTIME   0
#define HAVE_MACH_ABSOLUTE_TIME 0
#define HAVE_PRAGMA_DEPRECATED  0
#define HAVE_SYMVER_ASM_LABEL   0
#define HAVE_SYMVER_GNU_ASM     0

/* one thread: the decoder runs in the caller's thread */
#define HAVE_THREADS     0
#define HAVE_PTHREADS    0
#define HAVE_W32THREADS  0
#define HAVE_OS2THREADS  0

#define CONFIG_SHARED                0
#define CONFIG_SMALL                 0
#define CONFIG_GRAY                  0
#define CONFIG_HARDCODED_TABLES      0
#define CONFIG_SAFE_BITSTREAM_READER 1
#define CONFIG_MEMORY_POISONING      0
#define CONFIG_ERROR_RESILIENCE      0
#define CONFIG_LINUX_PERF            0
#define CONFIG_MACOS_KPERF           0

#define av_restrict                  /* FFmpeg's configure picks restrict or nothing */

#endif
