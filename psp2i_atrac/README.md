# psp2i_atrac

`psp2i_atrac.dll`: ATRAC3 / ATRAC3plus audio and H.264 video decoding in one
small DLL. Programs load it by name at run time and use only the functions
`at3_export.c` (audio) and `h264_export.c` (video) export, so anyone can build
their own and put it in place of a shipped one.

## Licence

Everything here is under the **GNU Lesser General Public License, version 2.1
or later** ([COPYING.LGPLv2.1](COPYING.LGPLv2.1)).

- **The decoders are FFmpeg's.** Downloaded unchanged at configure time from
  FFmpeg's release tag `n5.1.4`: https://github.com/FFmpeg/FFmpeg/tree/n5.1.4.
  The configure step checks every downloaded file for FFmpeg's LGPL notice and
  leaves the DLL out if one lacks it. Nothing GPL-only is used.
  - Audio: libavcodec's `atrac*.c` and the few files they use (bit reader,
    VLC, MDCT / FFT, sine windows, float DSP).
  - Video: libavcodec's H.264 decoder (`h264*.c` with CABAC, Exp-Golomb, the
    H.264 DSP, prediction and motion compensation, video DSP, A/53 captions,
    film grain) and the libavutil files it uses for buffers, pixel formats,
    image sizes and frame side data. Plain C only: no assembly, no threads, no
    hardware decoding.
- **This repository's own code**: `at3_export.c` and `h264_export.c` (the
  DLL's interface), `compat/` (stand-ins for the parts of FFmpeg's framework
  the ATRAC decoder touches: configuration, codec context and frame, logging,
  memory, once-only init, asserts), `compat_h264/` (the H.264 half's build
  configuration and stand-ins for the framework calls it makes that the DLL
  does not take from FFmpeg: frames, picture buffers without FFmpeg's decode
  layer, the frame-thread calls with one thread, memory resizing, a few helpers),
  `tests/` and the build scripts. Written for this DLL, not taken from FFmpeg,
  and licensed LGPL-2.1-or-later with it. Copyright (C) 2026 zmbkilla
  (the audio half) and rolandhazoto (the video half and its build).
- FFmpeg's files keep their own authors' copyright notices; they are not
  stored in this repository, only downloaded by the build.

Every build also writes `licenses/psp2i_atrac-source.zip` next to the DLL:
the complete source of that exact build (FFmpeg's files included), which ships
with it.

## Interface

Audio: `psp2i_atrac_api()` (1), `psp2i_at3p_open/decode/flush/close` and
`psp2i_at3_open/decode/flush/close` (see `at3_export.c`).

Video: `psp2i_h264_api()` (1), `psp2i_h264_open()`,
`psp2i_h264_decode(ctx, au, size, pts, planes[3], strides[3], &width, &height, &out_pts)`
(one Annex B access unit in, an 8-bit 4:2:0 picture out, cropped as the stream
says, with the time stamp of the access unit it came from; returns 1 with a
picture, 0 without, below 0 on errors; `au` NULL hands out the pictures the
decoder still holds), `psp2i_h264_close(ctx)` (see `h264_export.c`).

## Build

CMake 3.16 or newer and a C compiler (e.g. Visual Studio):

    cmake -S . -B build
    cmake --build build --config Release

The DLL is `build/Release/psp2i_atrac.dll` (or `build/psp2i_atrac.dll` with a
single-configuration generator), with `licenses/` beside it. Configuring once
needs internet access to download FFmpeg's files; set `PSP2I_FFMPEG_DIR` to an
existing copy of them (the source zip has one) to build offline.

`test_h264` (built next to the DLL) decodes a small H.264 stream it writes
itself (no game data) through the DLL's exports and checks every sample:
`build/Release/test_h264.exe`, or `ctest -C Release`.

Another CMake project can also build it with `add_subdirectory()`.
