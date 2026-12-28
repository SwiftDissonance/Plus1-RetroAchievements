# SPDX-License-Identifier: LGPL-2.1-or-later
# Copyright (C) 2026 zmbkilla
# Part of psp2i_atrac; GNU Lesser General Public License 2.1 or later (COPYING.LGPLv2.1).
#
# Built on its own (cmake -S . -B build) or from another CMake project
# (add_subdirectory).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(psp2i_atrac C)
endif()

# psp2i_atrac.dll -- ATRAC3 / ATRAC3plus audio and H.264 video decoding.
#
# The decoders are FFmpeg's own: libavcodec's atrac*.c, with the bit reader,
# VLC builder, MDCT / FFT, sine windows and float DSP they use, and its H.264
# decoder with the libavutil files it uses (listed below), downloaded at
# configure time from FFmpeg's release tag below (reproducible builds). All
# of it is under the GNU Lesser General Public License 2.1 or later; the
# configure step checks every downloaded file for FFmpeg's LGPL notice and
# leaves the DLL out if one lacks it. It is built as its own DLL and loaded at
# run time by the program that uses it, which never links it -- the LGPL boundary
# is the DLL. The LGPL text and a note on where the source comes from ship
# next to it (licenses/).
#
# compat/ is this project's own: stand-ins for the parts of FFmpeg's
# framework the decoder touches (configuration, the codec context and frame,
# logging, memory, once-only init, asserts) -- not FFmpeg code; compat_h264/
# the same for the H.264 half, which is compiled with FFmpeg's own headers.
# at3_export.c and h264_export.c are the DLL's interface.

set(PSP2I_FFMPEG_TAG "n5.1.4" CACHE STRING "FFmpeg release tag the ATRAC and H.264 decoder sources come from")
# PSP2I_FFMPEG_DIR: an existing copy of those files (the source zip below
# carries one) instead of downloading them.
if(PSP2I_FFMPEG_DIR)
    set(FF_DIR "${PSP2I_FFMPEG_DIR}")
else()
    set(FF_DIR "${CMAKE_BINARY_DIR}/_deps/ffmpeg_atrac/${PSP2I_FFMPEG_TAG}")
endif()
set(FF_URL "https://raw.githubusercontent.com/FFmpeg/FFmpeg/${PSP2I_FFMPEG_TAG}")
set(FF_ATRAC_FILES
    libavcodec/atrac.c libavcodec/atrac.h libavcodec/atrac3.c libavcodec/atrac3data.h
    libavcodec/atrac3plus.c libavcodec/atrac3plus.h libavcodec/atrac3plus_data.h
    libavcodec/atrac3plusdec.c libavcodec/atrac3plusdsp.c
    libavcodec/get_bits.h libavcodec/vlc.c libavcodec/vlc.h libavcodec/mathops.h libavcodec/bytestream.h
    libavcodec/fft.h libavcodec/fft-internal.h libavcodec/fft_template.c libavcodec/fft_float.c
    libavcodec/fft_init_table.c libavcodec/fft_table.h libavcodec/mdct_template.c libavcodec/mdct_float.c
    libavcodec/sinewin.h libavcodec/sinewin_tablegen.h libavcodec/sinewin.c
    libavcodec/avfft.h
    libavutil/float_dsp.c libavutil/float_dsp.h libavutil/intreadwrite.h libavutil/bswap.h
    libavutil/qsort.h libavutil/reverse.h libavutil/reverse.c)
set(FF_FILES ${FF_ATRAC_FILES})
set(FF_SOURCES
    libavcodec/atrac.c libavcodec/atrac3.c libavcodec/atrac3plus.c libavcodec/atrac3plusdec.c
    libavcodec/atrac3plusdsp.c libavcodec/vlc.c libavcodec/fft_float.c libavcodec/fft_init_table.c
    libavcodec/mdct_float.c libavcodec/sinewin.c libavutil/float_dsp.c libavutil/reverse.c)
# FFmpeg's H.264 decoder (h264dec.c and what it selects in FFmpeg's configure:
# CABAC, Exp-Golomb, chroma MC, DSP, parameter sets, intra prediction, qpel MC,
# video DSP, A/53 captions, film grain), and the FFmpeg utility files it uses
# for buffers, pixel formats, image sizes and frame side data. Compiled with
# FFmpeg's own headers (below) and compat_h264/, apart from the ATRAC half.
set(FF_H264_SOURCES
    libavcodec/h264dec.c libavcodec/h264_cabac.c libavcodec/h264_cavlc.c libavcodec/h264_direct.c
    libavcodec/h264_loopfilter.c libavcodec/h264_mb.c libavcodec/h264_picture.c libavcodec/h264_refs.c
    libavcodec/h264_sei.c libavcodec/h264_slice.c libavcodec/h264data.c libavcodec/h274.c
    libavcodec/atsc_a53.c libavcodec/cabac.c libavcodec/golomb.c libavcodec/h264chroma.c
    libavcodec/h264dsp.c libavcodec/h264idct.c libavcodec/h264_parse.c libavcodec/h2645_parse.c
    libavcodec/h264_ps.c libavcodec/h264pred.c libavcodec/h264qpel.c libavcodec/videodsp.c
    libavcodec/startcode.c libavcodec/mathtables.c libavcodec/profiles.c
    libavutil/buffer.c libavutil/imgutils.c libavutil/pixdesc.c libavutil/rational.c
    libavutil/stereo3d.c libavutil/display.c libavutil/film_grain_params.c
    libavutil/video_enc_params.c libavutil/log2_tab.c libavutil/error.c libavutil/mathematics.c)
set(FF_H264_HEADERS
    libavcodec/atsc_a53.h libavcodec/avcodec.h libavcodec/bit_depth_template.c libavcodec/cabac.h
    libavcodec/cabac_functions.h libavcodec/codec.h libavcodec/codec_desc.h libavcodec/codec_id.h
    libavcodec/codec_internal.h libavcodec/codec_par.h libavcodec/defs.h libavcodec/error_resilience.h
    libavcodec/golomb.h libavcodec/h264.h libavcodec/h2645_parse.h libavcodec/h264_mb_template.c
    libavcodec/h264_mc_template.c libavcodec/h264_mvpred.h libavcodec/h264_parse.h libavcodec/h264_ps.h
    libavcodec/h264_sei.h libavcodec/h264addpx_template.c libavcodec/h264chroma.h
    libavcodec/h264chroma_template.c libavcodec/h264data.h libavcodec/h264dec.h libavcodec/h264dsp.h
    libavcodec/h264dsp_template.c libavcodec/h264idct.h libavcodec/h264idct_template.c
    libavcodec/h264pred.h libavcodec/h264pred_template.c libavcodec/h264qpel.h
    libavcodec/h264qpel_template.c libavcodec/h274.h libavcodec/hevc.h libavcodec/hpel_template.c
    libavcodec/hwaccels.h libavcodec/hwconfig.h libavcodec/internal.h libavcodec/me_cmp.h
    libavcodec/mpegutils.h libavcodec/packet.h libavcodec/pel_template.c libavcodec/pixels.h
    libavcodec/profiles.h libavcodec/qpeldsp.h libavcodec/rectangle.h libavcodec/rnd_avg.h
    libavcodec/sei.h libavcodec/startcode.h libavcodec/thread.h libavcodec/threadframe.h
    libavcodec/version_major.h libavcodec/videodsp.h libavcodec/videodsp_template.c
    libavutil/attributes.h libavutil/avassert.h libavutil/avstring.h libavutil/avutil.h
    libavutil/buffer.h libavutil/buffer_internal.h libavutil/channel_layout.h libavutil/common.h
    libavutil/dict.h libavutil/display.h libavutil/error.h libavutil/film_grain_params.h
    libavutil/frame.h libavutil/hwcontext.h libavutil/imgutils.h libavutil/imgutils_internal.h
    libavutil/internal.h libavutil/intfloat.h libavutil/intmath.h libavutil/libm.h libavutil/log.h
    libavutil/macros.h libavutil/mathematics.h libavutil/mem.h libavutil/mem_internal.h libavutil/opt.h
    libavutil/pixdesc.h libavutil/pixfmt.h libavutil/rational.h libavutil/samplefmt.h
    libavutil/stereo3d.h libavutil/thread.h libavutil/timecode.h libavutil/timer.h libavutil/version.h
    libavutil/video_enc_params.h
    compat/atomics/win32/stdatomic.h)
list(APPEND FF_FILES ${FF_H264_SOURCES} ${FF_H264_HEADERS})

set(FF_OK TRUE)
foreach(f ${FF_FILES})
    if(NOT EXISTS "${FF_DIR}/${f}")
        file(DOWNLOAD "${FF_URL}/${f}" "${FF_DIR}/${f}" STATUS st TIMEOUT 60)
        list(GET st 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${FF_DIR}/${f}")
            set(FF_OK FALSE)
            message(WARNING "ATRAC: could not download FFmpeg's ${f} (${st}); ATRAC music will be silent and movies black")
            break()
        endif()
    endif()
    # The licence guard: FFmpeg's LGPL notice in the file's header, or the file is not used.
    file(READ "${FF_DIR}/${f}" head LIMIT 2000)
    string(REGEX REPLACE "[ \t\r\n*]+" " " head "${head}")
    if(NOT head MATCHES "GNU Lesser General Public License")
        set(FF_OK FALSE)
        message(WARNING "ATRAC: ${f} does not carry FFmpeg's LGPL notice; the decoder DLL is left out (silent music, black movies)")
        break()
    endif()
endforeach()
set(FF_LICENSE "${FF_DIR}/COPYING.LGPLv2.1")
if(NOT EXISTS "${FF_LICENSE}")
    file(DOWNLOAD "${FF_URL}/COPYING.LGPLv2.1" "${FF_LICENSE}" STATUS st TIMEOUT 60)
endif()

if(FF_OK)
    if(NOT FF_ANNOUNCED)
        message(STATUS "ATRAC and H.264: FFmpeg ${PSP2I_FFMPEG_TAG} decoder sources (LGPL-2.1+)")
        set(FF_ANNOUNCED TRUE CACHE INTERNAL "")
    endif()
    # The ATRAC half is compiled from its own copy of its files: next to the H.264
    # files, FFmpeg's real headers (avcodec.h, attributes.h, ...) would be found
    # before compat/'s stand-ins, since a quoted include looks beside its file first.
    set(FF_ATRAC_DIR "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg_atrac_only")
    foreach(f ${FF_ATRAC_FILES})
        configure_file("${FF_DIR}/${f}" "${FF_ATRAC_DIR}/${f}" COPYONLY)
    endforeach()
    list(TRANSFORM FF_SOURCES PREPEND "${FF_ATRAC_DIR}/")
    add_library(psp2i_atrac SHARED ${FF_SOURCES} compat/ffcompat.c at3_export.c)
    # compat/ first: its config.h and framework headers stand in for FFmpeg's
    target_include_directories(psp2i_atrac PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/compat
        ${CMAKE_CURRENT_SOURCE_DIR}/compat/libavutil ${CMAKE_CURRENT_SOURCE_DIR}/compat/libavcodec ${FF_ATRAC_DIR} ${FF_ATRAC_DIR}/libavcodec)
    target_compile_definitions(psp2i_atrac PRIVATE HAVE_AV_CONFIG_H)
    if(MSVC)
        target_compile_options(psp2i_atrac PRIVATE /W0)
        target_compile_definitions(psp2i_atrac PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
    endif()
    if(NOT WIN32)
        target_link_libraries(psp2i_atrac PRIVATE m)
    endif()
    # The H.264 half: FFmpeg's own headers, our compat_h264/ configuration and
    # stand-ins, never compat/ (the ATRAC half's smaller stand-ins for the same
    # names). Both halves share compat/ffcompat.c's memory and logging.
    list(TRANSFORM FF_H264_SOURCES PREPEND "${FF_DIR}/" OUTPUT_VARIABLE FF_H264_PATHS)
    add_library(psp2i_h264 OBJECT ${FF_H264_PATHS} compat_h264/h264compat.c h264_export.c)
    target_include_directories(psp2i_h264 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/compat_h264 ${FF_DIR})
    target_compile_definitions(psp2i_h264 PRIVATE HAVE_AV_CONFIG_H)
    set_target_properties(psp2i_h264 PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        # FFmpeg's own <stdatomic.h> for Visual C (what FFmpeg's MSVC builds use)
        target_include_directories(psp2i_h264 BEFORE PRIVATE ${FF_DIR}/compat/atomics/win32)
        target_compile_options(psp2i_h264 PRIVATE /W0)
        target_compile_definitions(psp2i_h264 PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
    endif()
    target_sources(psp2i_atrac PRIVATE $<TARGET_OBJECTS:psp2i_h264>)
    # In Release/ or Debug/ of the build tree.
    if(WIN32)   # psp2i_atrac.dll with mingw/Zig too (no "lib"); Linux keeps libpsp2i_atrac.so, the name the game opens
        set_target_properties(psp2i_atrac PROPERTIES PREFIX "")
    endif()
    set_target_properties(psp2i_atrac PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Release
        RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/Debug)
    # The LGPL text, the source note and the DLL's complete source, next to the DLL.
    set(FF_NOTE "${CMAKE_CURRENT_BINARY_DIR}/psp2i_atrac.txt")
    file(WRITE "${FF_NOTE}"
"psp2i_atrac.dll -- ATRAC3 / ATRAC3plus audio and H.264 video decoding

This DLL is FFmpeg's ATRAC3, ATRAC3plus and H.264 decoders (FFmpeg release
${PSP2I_FFMPEG_TAG}, https://github.com/FFmpeg/FFmpeg/tree/${PSP2I_FFMPEG_TAG}),
built with this project's own small compatibility layer and interface
(the psp2i_atrac repository, which builds it). All of it is licensed under the GNU Lesser
General Public License, version 2.1 or later (COPYING.LGPLv2.1).

Its complete source -- FFmpeg's files, the compatibility layer and interface,
and the build script -- is in psp2i_atrac-source.zip next to this file, with
build instructions in its README.txt. You may change it and replace this DLL
with your own build: it is loaded by name at run time and only the functions
exported by at3_export.c and h264_export.c are used.
")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ff_files.txt" "${FF_FILES}")
    add_custom_command(TARGET psp2i_atrac POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i_atrac>/licenses
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FF_NOTE} $<TARGET_FILE_DIR:psp2i_atrac>/licenses/psp2i_atrac.txt)
    if(EXISTS "${FF_LICENSE}")
        add_custom_command(TARGET psp2i_atrac POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FF_LICENSE} $<TARGET_FILE_DIR:psp2i_atrac>/licenses/COPYING.LGPLv2.1)
    endif()
    # The files this build puts in licenses/, by name: a build that ships the DLL (the port's release
    # build) copies exactly these, never older files left in that folder.
    set(_atrac_licenses psp2i_atrac.txt psp2i_atrac-source.zip)
    if(EXISTS "${FF_LICENSE}")
        list(APPEND _atrac_licenses COPYING.LGPLv2.1)
    endif()
    set_property(GLOBAL PROPERTY PSP2I_ATRAC_LICENSES ${_atrac_licenses})
    # The source zip, made on every build (it is small), so it always matches
    # the DLL: see pack_source.cmake.
    add_custom_target(psp2i_atrac_source
        COMMAND ${CMAKE_COMMAND} -DFF_DIR=${FF_DIR} -DFF_LIST=${CMAKE_CURRENT_BINARY_DIR}/ff_files.txt
            -DFF_TAG=${PSP2I_FFMPEG_TAG} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}
            -DSTAGE=${CMAKE_CURRENT_BINARY_DIR}/source_stage
            -DOUT=$<TARGET_FILE_DIR:psp2i_atrac>/licenses/psp2i_atrac-source.zip
            -P ${CMAKE_CURRENT_SOURCE_DIR}/pack_source.cmake
        VERBATIM)
    add_dependencies(psp2i_atrac_source psp2i_atrac)
endif()

# test_h264: decodes a small H.264 stream the test writes itself through the
# DLL's exports (tests/; not part of the DLL or its source zip).
if(TARGET psp2i_atrac AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_h264.c")
    add_executable(test_h264 tests/test_h264.c)
    add_dependencies(test_h264 psp2i_atrac)
    set_target_properties(test_h264 PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR}/Release
        RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_BINARY_DIR}/Debug)
    if(MSVC)
        target_compile_definitions(test_h264 PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    if(NOT WIN32)
        target_link_libraries(test_h264 PRIVATE ${CMAKE_DL_LIBS})
    endif()
    add_test(NAME test_h264 COMMAND test_h264 $<TARGET_FILE:psp2i_atrac>)
endif()
