
cmake_minimum_required(VERSION 3.16)
project(psp2i C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(cmake/Version.cmake)   # ../VERSION -> plus1_version.h

if(ANDROID)   # as on a PC: char has a sign, and a * b + c is rounded twice (as the PSP does, and as the other players' games do)
    add_compile_options(-fsigned-char -ffp-contract=off)
endif()

set(PSPRECOMP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../psprecomp CACHE PATH "psprecomp toolkit source")
add_subdirectory(${PSPRECOMP_DIR} psprecomp EXCLUDE_FROM_ALL)

option(PSP2I_TRACE "Build the generated code with function-entry tracing" OFF)
option(PSP2I_PROD "Community build: no arguments, checks for its data, copies to ../prod" OFF)
# Where the community build and its licenses/ are copied. ../prod is what the Windows setup packs, so
# only a Windows build fills it; elsewhere nothing is copied unless a folder is named here.
if(PSP2I_PROD)
    if(WIN32)
        set(PSP2I_PROD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../prod CACHE PATH "Where the community build is copied")
    else()
        set(PSP2I_PROD_DIR "" CACHE PATH "Where the community build is copied (empty: nowhere)")
    endif()
endif()

# The game code: gen/recomp_funcs.c, and the parts allegrexrecomp writes with --parts N
# (gen/recomp_funcs_00.c ..), compiled in parallel. build_port.bat emits 12 parts.

# The game code's folder: gen/ (build_port.bat regen); PSP2I_GEN_DIR names another one (a Linux
# build's gen kept outside the repository).
set(PSP2I_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/gen" CACHE PATH "The folder allegrexrecomp emit wrote")
file(GLOB PSP2I_GEN_PARTS CONFIGURE_DEPENDS ${PSP2I_GEN_DIR}/recomp_funcs_[0-9][0-9].c)
set(PSP2I_GEN_SOURCES ${PSP2I_GEN_DIR}/recomp_funcs.c ${PSP2I_GEN_PARTS})

# Linux: the window, its OpenGL context and its input through SDL3
# (host/win_sdl.c). The Windows-only files below (d3d11.c, gl_wgl.c, duck_win.c, stickykeys.c,
# font_win.c, web_overlay.cpp) build everywhere: elsewhere they are their own stand-ins.
set(PSP2I_PLATFORM_SOURCES)
if(NOT WIN32)
    set(PSP2I_PLATFORM_SOURCES host/win_sdl.c host/touch.c host/android.c)
endif()

set(PSP2I_SOURCES
    host/main.c
    host/oracle.c
    host/d3d11.c
    host/present.c
    host/gl_load.c
    host/gl_ge.c
    host/gl_wgl.c
    host/input_sdl.c
    host/pad_pick.c
    host/key_bind.c
    host/pad_bind.c
    host/audio_sdl.c
    host/atrac_at3.c
    host/video_h264.c
    host/duck_win.c
    host/framerate.c
    host/menu.c
    host/menu_draw.c
    host/ui.c
    host/icons.c
    third_party/kenney/button_icons.c
    host/ui_layer.c
    third_party/mplus/mplus_rounded.c
    host/menu_font.c
    host/camera.c
    host/lockon.c
    host/boss_fade.c
    host/list_page.c
    host/fpview.c
    host/stickykeys.c
    host/gamelog.c
    host/logfile.c
    host/modelx.c
    host/extram.c
    host/crash_memory.c
    host/linux_log.c
    host/savelist.c
    host/effect_limit.c
    host/small_text.c
    host/bubble_size.c
    host/hud_size.c
    host/glbread.c
    host/functrace.c
    host/gametrace.c
    host/fadelog.c
    host/lifetime.c
    host/rateaudit.c
    host/prod.c
    host/font_win.c
    host/web_overlay.cpp
    ${PSP2I_PLATFORM_SOURCES}
    host/adhoc_link.c
    host/join_prompt.c
    host/choice_prompt.c
    host/achievements.c
    host/badges.c
    host/update.c
    host/plugins.c
    host/discs.c
    host/voices.c
    host/voices_make.c
    ${PSPRECOMP_DIR}/tools/allegrexrecomp/decode.c
    ${PSP2I_GEN_SOURCES}
    ${PSP2I_GEN_DIR}/recomp_imports.c
)
if(ANDROID)
    # The app's libplus1.so: everything but the game's code, which the player's PC builds (build_game.sh --android,
    # the setups) and host/android.c loads. That takes its functions from here, so all of them stay and are exported.
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/GameAbi.cmake)
    psp2i_game_abi(PSP2I_GAME_ABI ${CMAKE_CURRENT_SOURCE_DIR})
    file(WRITE ${CMAKE_BINARY_DIR}/abi.txt "${PSP2I_GAME_ABI}")
    list(REMOVE_ITEM PSP2I_SOURCES ${PSP2I_GEN_SOURCES} ${PSP2I_GEN_DIR}/recomp_imports.c)
    add_library(psp2i SHARED ${PSP2I_SOURCES})
    set_target_properties(psp2i PROPERTIES OUTPUT_NAME plus1)
    target_compile_definitions(psp2i PRIVATE PSP2I_GLES)
    if(PSP2I_STAND_IN)   # tools/test_android.sh
        target_compile_definitions(psp2i PRIVATE PSP2I_STAND_IN)
    endif()
    target_link_options(psp2i PRIVATE -Wl,-Bsymbolic -Wl,-z,max-page-size=16384)
    add_executable(plus1_guard android/guard.c)      # for the app that builds the game file itself
    target_link_libraries(psp2i PRIVATE -Wl,--whole-archive psprecomp -Wl,--no-whole-archive log)
else()
    add_executable(psp2i ${PSP2I_SOURCES})
    # The file is named after the project; the target stays psp2i.
    set_target_properties(psp2i PROPERTIES OUTPUT_NAME InfinityPlus1)
endif()
target_include_directories(psp2i PRIVATE ${PSP2I_GEN_DIR} ${PSPRECOMP_DIR}/tools/allegrexrecomp ${PLUS1_VERSION_DIR})
target_link_libraries(psp2i PRIVATE psprecomp)

# online-core: Internet Multi Mode through a PSP2i server (docs/protocol.md). ENet is in ../net.
include(${CMAKE_CURRENT_SOURCE_DIR}/../net/CMakeLists.txt)
target_sources(psp2i PRIVATE
    host/online/online.c
    host/online/online_rates.c
    host/online/online_move.c
    host/online/online_drops.c
    host/online/online_events.c
    host/online/oc_client.c
    host/online/oc_saved.c
    host/online/oc_ini.c
    host/online/online_http.c
    host/online/online_np.c
    host/online/online_inet.c
    host/online/online_matching.c)
target_link_libraries(psp2i PRIVATE psp2i_enet psp2i_net)
set_source_files_properties(host/update.c PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/recomp_achievements/third_party/cjson)   # cJSON, which psp2i_ra holds
if(WIN32)
    target_link_libraries(psp2i PRIVATE bcrypt)
endif()

if(CMAKE_DL_LIBS)
    target_link_libraries(psp2i PRIVATE ${CMAKE_DL_LIBS})
endif()
option(PSP2I_WASM_PLUGINS "Run WebAssembly (.wasm) plugins (WAMR, third_party/wamr)" ON)
if(PSP2I_WASM_PLUGINS)
    add_subdirectory(cmake/wamr)
    target_link_libraries(psp2i PRIVATE psp2i_wasm)
    target_compile_definitions(psp2i PRIVATE PSP2I_WASM_PLUGINS)
endif()

# RetroAchievements (host/achievements.c, docs/retroachievements.md)
add_subdirectory(cmake/retroachievements)
target_link_libraries(psp2i PRIVATE psp2i_ra)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/example/example_plugin.c)
    add_library(psp2i_example_plugin SHARED plugins/example/example_plugin.c)
    target_include_directories(psp2i_example_plugin PRIVATE host)
    set_target_properties(psp2i_example_plugin PROPERTIES PREFIX "" OUTPUT_NAME example_plugin)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/plugins/item_trading/item_trading.c)
    add_library(psp2i_item_trading SHARED plugins/item_trading/item_trading.c)
    target_include_directories(psp2i_item_trading PRIVATE host)
    set_target_properties(psp2i_item_trading PROPERTIES PREFIX "" OUTPUT_NAME item_trading)
    add_dependencies(psp2i psp2i_item_trading)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/plugins
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_item_trading> $<TARGET_FILE_DIR:psp2i>/plugins)
endif()

if(MSVC)
    target_compile_options(psp2i PRIVATE /bigobj /W1)
    set_source_files_properties(${PSP2I_GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "/O1;/Gy")
    target_link_options(psp2i PRIVATE /STACK:16777216)
    target_link_libraries(psp2i PRIVATE user32 gdi32 dbghelp winmm d3d11 d3dcompiler dxguid secur32 crypt32 ws2_32 winhttp bcrypt ole32)
    target_compile_options(psp2i PRIVATE /Zi)
    target_compile_options(psprecomp PRIVATE /Zi)
    target_link_options(psp2i PRIVATE /DEBUG /OPT:REF /OPT:ICF)
elseif(WIN32)
    # Zig (zig cc, x86_64-windows-gnu; cmake/zig-toolchain.cmake): the same choices as above.
    set_source_files_properties(${PSP2I_GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-O1")
    target_link_options(psp2i PRIVATE -Wl,--stack,16777216 -Wl,--subsystem,windows)
    set_source_files_properties(host/online/oc_client.c PROPERTIES COMPILE_OPTIONS -Wno-date-time)   # zig cc makes __DATE__ an error
    set_source_files_properties(host/web_overlay.cpp PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/cmake/zig-include)   # EventToken.h for WebView2.h
    target_link_libraries(psp2i PRIVATE user32 gdi32 dbghelp winmm d3d11 d3dcompiler_47 dxguid secur32 crypt32 ws2_32 winhttp bcrypt ole32)
else()
    # Linux (gcc or clang): the same choices; SDL3 is loaded at run time (dlopen).
    set_source_files_properties(${PSP2I_GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-O1")
    if(PSP2I_ZIG)   # zig cc makes __DATE__ an error, as on Windows
        set_source_files_properties(host/online/oc_client.c PROPERTIES COMPILE_OPTIONS -Wno-date-time)
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(psp2i PRIVATE Threads::Threads m)
endif()

# Every file the build downloads comes from the offline kit first (deps/ or PSP2I_DEPS),
# SHA-256 checked, and a download fills that kit: cmake/Deps.cmake.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Deps.cmake)

enable_testing()     # before psp2i_atrac, whose test_h264 registers with CTest
set(PSP2I_ATRAC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../psp2i_atrac" CACHE PATH "The psp2i_atrac repository (ATRAC decoder DLL)")
# FFmpeg's ATRAC decoder files for psp2i_atrac, from the offline kit: copied into the build
# tree and handed over as PSP2I_FFMPEG_DIR, so psp2i_atrac downloads nothing itself. Only
# when psp2i_atrac asks for the FFmpeg tag the kit pins, and no PSP2I_FFMPEG_DIR is given.
if(NOT PSP2I_FFMPEG_DIR AND (NOT DEFINED PSP2I_FFMPEG_TAG OR PSP2I_FFMPEG_TAG STREQUAL PSP2I_FFMPEG_KIT_TAG))
    set(_ff_stage "${CMAKE_BINARY_DIR}/_deps/ffmpeg_kit/${PSP2I_FFMPEG_KIT_TAG}")
    set(_ff_ok TRUE)
    foreach(_ff ${PSP2I_FFMPEG_FILES})
        # (older builds downloaded them into _deps/ffmpeg_atrac: taken into the kit if right)
        psp2i_dep("${PSP2I_FFMPEG_KIT}/${_ff}" _ff_src SEED "${CMAKE_BINARY_DIR}/_deps/ffmpeg_atrac/${PSP2I_FFMPEG_KIT_TAG}/${_ff}")
        if(NOT _ff_src)
            set(_ff_ok FALSE)
            break()
        endif()
        get_filename_component(_ff_dir "${_ff_stage}/${_ff}" DIRECTORY)
        file(MAKE_DIRECTORY "${_ff_dir}")
        file(COPY_FILE "${_ff_src}" "${_ff_stage}/${_ff}" ONLY_IF_DIFFERENT)
    endforeach()
    if(_ff_ok)
        set(PSP2I_FFMPEG_DIR "${_ff_stage}")
    endif()
endif()
if(EXISTS "${PSP2I_ATRAC_DIR}/CMakeLists.txt")
    add_subdirectory("${PSP2I_ATRAC_DIR}" "${CMAKE_BINARY_DIR}/psp2i_atrac")
else()
    message(WARNING "ATRAC: no psp2i_atrac repository at ${PSP2I_ATRAC_DIR}; ATRAC music will be silent")
endif()
if(TARGET psp2i_atrac)
    add_dependencies(psp2i psp2i_atrac psp2i_atrac_source)
    if(NOT WIN32)   # Linux: libpsp2i_atrac.so next to the game, where it looks for it
        add_custom_command(TARGET psp2i POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_atrac> $<TARGET_FILE_DIR:psp2i>)
    endif()
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchWebView.cmake)
set(PSP2I_WEBVIEW_INC "")
if(WIN32)   # the overlay is WebView2 (Windows); Linux has none yet
    psp2i_fetch_webview(PSP2I_WEBVIEW_INC)
endif()
set_source_files_properties(host/web_overlay.cpp PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:MSVC>:/std:c++17>")
if(PSP2I_WEBVIEW_INC)
    target_include_directories(psp2i PRIVATE ${PSP2I_WEBVIEW_INC})
    target_compile_definitions(psp2i PRIVATE PSP2I_WEBVIEW)
    if(WIN32)
        target_link_libraries(psp2i PRIVATE advapi32 ole32 shell32 shlwapi user32 version)
    endif()
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/licenses
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/webview/LICENSE $<TARGET_FILE_DIR:psp2i>/licenses/webview-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/webview/WebView2-LICENSE.txt $<TARGET_FILE_DIR:psp2i>/licenses/WebView2-LICENSE.txt)
elseif(WIN32)
    target_link_libraries(psp2i PRIVATE shell32)
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchSDL3.cmake)
set(PSP2I_SDL3_PATH "")
if(WIN32)   # SDL3.dll from the pinned release; Linux: libSDL3.so.0 built from its source
    psp2i_fetch_sdl3(PSP2I_SDL3_PATH)
else()
    psp2i_build_sdl3_linux(PSP2I_SDL3_TARGET)
    if(PSP2I_SDL3_TARGET)
        add_dependencies(psp2i ${PSP2I_SDL3_TARGET})
        add_custom_command(TARGET psp2i POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_SONAME_FILE:${PSP2I_SDL3_TARGET}> $<TARGET_FILE_DIR:psp2i>
            COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:psp2i>/licenses
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/sdl3-src/SDL3-${PSP2I_SDL3_VERSION}/LICENSE.txt
                    $<TARGET_FILE_DIR:psp2i>/licenses/SDL3-LICENSE.txt)
    endif()
endif()
if(PSP2I_SDL3_PATH)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_PATH} $<TARGET_FILE_DIR:psp2i>)
endif()

if(CMAKE_CONFIGURATION_TYPES)
    set(PSP2I_LICENSE_DIRS ${CMAKE_BINARY_DIR}/$<CONFIG>/licenses)
else()
    set(PSP2I_LICENSE_DIRS ${CMAKE_BINARY_DIR}/licenses)
endif()
if(PSP2I_PROD AND PSP2I_PROD_DIR)
    list(APPEND PSP2I_LICENSE_DIRS ${PSP2I_PROD_DIR}/licenses)
endif()
set(PSP2I_LICENSE_CMDS)
foreach(d ${PSP2I_LICENSE_DIRS})
    if(PSP2I_PROD AND PSP2I_PROD_DIR AND d STREQUAL "${PSP2I_PROD_DIR}/licenses")
        # prod\licenses starts empty on every release build and gets exactly the files named here and
        # below (webview, SDL3, psp2i_atrac): the licence of a part that was removed never stays and
        # gets packed by build_setup_exe.bat. Only that one folder is emptied.
        list(APPEND PSP2I_LICENSE_CMDS COMMAND ${CMAKE_COMMAND} -E remove_directory ${d})
    endif()
    list(APPEND PSP2I_LICENSE_CMDS
        COMMAND ${CMAKE_COMMAND} -E make_directory ${d}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE ${d}/PSP2I_Recomp-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSPRECOMP_DIR}/LICENSE ${d}/psprecomp-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSPRECOMP_DIR}/THIRD_PARTY.txt ${d}/psprecomp-THIRD_PARTY.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xbr/LICENSE ${d}/xBR-Hyllian-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/../net/enet/LICENSE ${d}/ENet-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xxhash/LICENSE ${d}/xxHash-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb/LICENSE ${d}/stb-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/recomp_achievements/LICENSE ${d}/RecompAchievements-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/recomp_achievements/third_party/rcheevos/LICENSE ${d}/rcheevos-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/recomp_achievements/third_party/cjson/LICENSE ${d}/cJSON-LICENSE.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mplus/OFL.txt ${d}/MPLUS-Rounded-OFL.txt
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/kenney/LICENSE.txt ${d}/Kenney-Input-Prompts-LICENSE.txt)
    if(PSP2I_WASM_PLUGINS)
        list(APPEND PSP2I_LICENSE_CMDS
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wamr/LICENSE ${d}/WAMR-LICENSE.txt
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wamr/core/iwasm/libraries/libc-wasi/sandboxed-system-primitives/src/LICENSE ${d}/WAMR-WASI-LICENSE.txt)
    endif()
endforeach()
file(GLOB_RECURSE PSP2I_SDL3_LICENSE "${CMAKE_BINARY_DIR}/_deps/sdl3/LICENSE.txt")
if(PSP2I_SDL3_PATH AND PSP2I_SDL3_LICENSE)
    list(GET PSP2I_SDL3_LICENSE 0 PSP2I_SDL3_LICENSE)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_LICENSE} $<TARGET_FILE_DIR:psp2i>/licenses/SDL3-LICENSE.txt)
elseif(PSP2I_SDL3_PATH)
    message(WARNING "SDL3: no LICENSE.txt found next to the fetched SDL3; licenses/ will lack it")
endif()
if(PSP2I_PROD AND PSP2I_PROD_DIR)
    # The rest of prod\licenses, from where each file comes from (not by copying a build folder, which can
    # hold files of removed parts). This target runs on every build, before psp2i.
    set(_pl ${PSP2I_PROD_DIR}/licenses)
    if(PSP2I_WEBVIEW_INC)
        list(APPEND PSP2I_LICENSE_CMDS
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/webview/LICENSE ${_pl}/webview-LICENSE.txt
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/_deps/webview/WebView2-LICENSE.txt ${_pl}/WebView2-LICENSE.txt)
    endif()
    if(PSP2I_SDL3_PATH AND PSP2I_SDL3_LICENSE)
        list(APPEND PSP2I_LICENSE_CMDS COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_LICENSE} ${_pl}/SDL3-LICENSE.txt)
    endif()
    if(TARGET psp2i_atrac)
        get_property(_atrac_licenses GLOBAL PROPERTY PSP2I_ATRAC_LICENSES)
        foreach(f ${_atrac_licenses})
            list(APPEND PSP2I_LICENSE_CMDS COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE_DIR:psp2i_atrac>/licenses/${f} ${_pl}/${f})
        endforeach()
    endif()
endif()
add_custom_target(psp2i_licenses ${PSP2I_LICENSE_CMDS} VERBATIM)
add_dependencies(psp2i psp2i_licenses)
if(PSP2I_PROD AND TARGET psp2i_atrac)
    add_dependencies(psp2i_licenses psp2i_atrac_source)   # the DLL's licences and its source zip are made first
endif()

add_executable(test_menu tests/test_menu.c host/menu.c host/menu_draw.c host/ui.c third_party/mplus/mplus_rounded.c host/icons.c third_party/kenney/button_icons.c host/key_bind.c host/pad_bind.c host/menu_font.c host/framerate.c host/camera.c host/online/oc_saved.c host/online/oc_ini.c)
target_include_directories(test_menu PRIVATE host host/online)
target_link_libraries(test_menu PRIVATE psprecomp psp2i_net)   # psp2i_net: proto.h (oc_saved.c's "auto")
add_test(NAME test_menu COMMAND test_menu)

if(PSP2I_TRACE)
    target_compile_definitions(psp2i PRIVATE PSPRECOMP_TRACE)
endif()

if(MSVC)
    target_link_options(psp2i PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
endif()

# The game's icon (resource 1: the exe, its window and the setup's shortcuts), in every Windows build.
set(PSP2I_ICON ${CMAKE_CURRENT_SOURCE_DIR}/../asset/icon.ico CACHE FILEPATH "Icon for the game exe")
if(WIN32 AND EXISTS ${PSP2I_ICON})
    file(TO_CMAKE_PATH ${PSP2I_ICON} PSP2I_ICON_PATH)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/psp2i_icon.rc "1 ICON \"${PSP2I_ICON_PATH}\"
")
    target_sources(psp2i PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/psp2i_icon.rc)
endif()

if(PSP2I_PROD)
    target_compile_definitions(psp2i PRIVATE PSP2I_PROD)
endif()
if(PSP2I_PROD AND PSP2I_PROD_DIR)
    add_custom_command(TARGET psp2i POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${PSP2I_PROD_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i> ${PSP2I_PROD_DIR}
        COMMENT "Copying the community build to ${PSP2I_PROD_DIR}")
    if(PSP2I_SDL3_PATH)
        add_custom_command(TARGET psp2i POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PSP2I_SDL3_PATH} ${PSP2I_PROD_DIR})
    endif()
    if(TARGET psp2i_item_trading)
        add_custom_command(TARGET psp2i POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory ${PSP2I_PROD_DIR}/plugins
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_item_trading> ${PSP2I_PROD_DIR}/plugins)
    endif()
    if(TARGET psp2i_atrac)
        add_custom_command(TARGET psp2i POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:psp2i_atrac> ${PSP2I_PROD_DIR})
    endif()
    # prod\licenses: the psp2i_licenses target (above) fills it afresh
endif()

if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/atrac_probe.c)
    add_executable(atrac_probe tools/atrac_probe.c host/atrac_at3.c)
    target_include_directories(atrac_probe PRIVATE host ${PSPRECOMP_DIR}/tools/allegrexrecomp)
    target_link_libraries(atrac_probe PRIVATE psprecomp)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/save_check.c)
    add_executable(save_check tools/save_check.c)
    target_link_libraries(save_check PRIVATE psprecomp)
endif()

if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/iso_check.c)
    add_executable(iso_check tools/iso_check.c)
    target_include_directories(iso_check PRIVATE ${PSPRECOMP_DIR}/tools/allegrexrecomp)
    target_link_libraries(iso_check PRIVATE psprecomp)
endif()

# Messages on screen, saves (docs/SAVES.md), texture packs (docs/TEXTURE_PACKS.md) (third_party/xxhash: BSD-2-Clause; third_party/stb: MIT or public domain)
target_sources(psp2i PRIVATE host/notice.c host/saves.c host/dlc_notice.c host/texture_pack.c)
# Button prompts follow CIRCLE/CROSS (host/prompts.c; third_party/xxhash)
target_sources(psp2i PRIVATE host/prompts.c)
# Texts the fan translation left in Japanese, our own English (host/text_fix.c)
target_sources(psp2i PRIVATE host/text_fix.c)
# TEXTURE SCALING (host/texscale.c; Direct3D 11)
target_sources(psp2i PRIVATE host/texscale.c)
add_executable(test_saves_import tests/test_saves_import.c host/saves.c host/notice.c host/menu.c host/menu_draw.c host/ui.c third_party/mplus/mplus_rounded.c host/icons.c third_party/kenney/button_icons.c host/key_bind.c host/pad_bind.c host/menu_font.c host/framerate.c host/camera.c)
target_compile_definitions(test_saves_import PRIVATE PSP2I_SAVES_TEST)
target_include_directories(test_saves_import PRIVATE host)
target_link_libraries(test_saves_import PRIVATE psprecomp)
add_test(NAME test_saves_import COMMAND test_saves_import)
if(WIN32)
    add_executable(test_adhoc_link tests/test_adhoc_link.c host/adhoc_link.c)
    target_include_directories(test_adhoc_link PRIVATE host)
    target_link_libraries(test_adhoc_link PRIVATE psprecomp ws2_32 bcrypt user32)
    add_test(NAME test_adhoc_link COMMAND test_adhoc_link)
    # adhoc_peer: one side of a Multi Mode link (host or join) for checks between two systems
    add_executable(adhoc_peer tests/adhoc_peer.c host/adhoc_link.c)
    target_include_directories(adhoc_peer PRIVATE host)
    target_link_libraries(adhoc_peer PRIVATE psprecomp ws2_32 bcrypt user32)
else()   # Linux: the same link on POSIX sockets and threads (host/adhoc_link_posix.h); SHA-256 from psp2i_net
    add_executable(test_adhoc_link tests/test_adhoc_link.c host/adhoc_link.c)
    target_include_directories(test_adhoc_link PRIVATE host)
    target_link_libraries(test_adhoc_link PRIVATE psprecomp psp2i_net Threads::Threads)
    add_test(NAME test_adhoc_link COMMAND test_adhoc_link)
    add_executable(adhoc_peer tests/adhoc_peer.c host/adhoc_link.c)
    target_include_directories(adhoc_peer PRIVATE host)
    target_link_libraries(adhoc_peer PRIVATE psprecomp psp2i_net Threads::Threads)
endif()
add_executable(test_achievements tests/test_achievements.c host/achievements.c host/badges.c host/notice.c host/menu.c host/menu_draw.c host/ui.c third_party/mplus/mplus_rounded.c host/icons.c third_party/kenney/button_icons.c host/key_bind.c host/pad_bind.c host/menu_font.c host/framerate.c host/camera.c)   # RetroAchievements against a pretend server
target_include_directories(test_achievements PRIVATE host ${PLUS1_VERSION_DIR})
target_link_libraries(test_achievements PRIVATE psprecomp psp2i_ra)
add_test(NAME test_achievements COMMAND test_achievements)
add_executable(test_update tests/test_update.c host/update.c)   # the updater against a pretend GitHub
target_include_directories(test_update PRIVATE host)
target_link_libraries(test_update PRIVATE psp2i_ra psp2i_net)
add_test(NAME test_update COMMAND test_update)
add_executable(test_texture_pack tests/test_texture_pack.c host/texture_pack.c host/texscale.c)
target_include_directories(test_texture_pack PRIVATE host)
target_link_libraries(test_texture_pack PRIVATE psprecomp)
add_test(NAME test_texture_pack COMMAND test_texture_pack)
add_executable(test_pad_pick tests/test_pad_pick.c host/pad_pick.c)   # local players: which controller
target_include_directories(test_pad_pick PRIVATE host)
add_test(NAME test_pad_pick COMMAND test_pad_pick)
add_executable(test_boss_fade tests/test_boss_fade.c host/boss_fade.c)   # the black results screen after a boss scene
target_include_directories(test_boss_fade PRIVATE host)
target_link_libraries(test_boss_fade PRIVATE psprecomp)
add_test(NAME test_boss_fade COMMAND test_boss_fade)
add_executable(test_camera tests/test_camera.c host/camera.c)   # a wall is not ground for the camera
target_include_directories(test_camera PRIVATE host)
target_link_libraries(test_camera PRIVATE psprecomp)
if(NOT WIN32)
    target_link_libraries(test_camera PRIVATE m)
endif()
add_test(NAME test_camera COMMAND test_camera)
add_executable(test_dlc_notice tests/test_dlc_notice.c host/dlc_notice.c)   # a save's DLC items without their files
target_include_directories(test_dlc_notice PRIVATE host)
target_link_libraries(test_dlc_notice PRIVATE psprecomp)
if(NOT WIN32)
    target_link_libraries(test_dlc_notice PRIVATE m)
endif()
add_test(NAME test_dlc_notice COMMAND test_dlc_notice)
add_executable(test_list_page tests/test_list_page.c host/list_page.c)   # Square + D-pad pages in the item lists
target_include_directories(test_list_page PRIVATE host)
target_link_libraries(test_list_page PRIVATE psprecomp)
add_test(NAME test_list_page COMMAND test_list_page)
add_executable(test_save_list tests/test_save_list.c host/savelist.c host/extram.c)   # the draw list while the game saves
target_include_directories(test_save_list PRIVATE host)
target_link_libraries(test_save_list PRIVATE psprecomp)
add_test(NAME test_save_list COMMAND test_save_list)
add_executable(test_effect_limit tests/test_effect_limit.c host/effect_limit.c host/extram.c)   # how many technics and effects fit
target_include_directories(test_effect_limit PRIVATE host)
target_link_libraries(test_effect_limit PRIVATE psprecomp)
add_test(NAME test_effect_limit COMMAND test_effect_limit)
add_executable(test_bubble_size tests/test_bubble_size.c host/bubble_size.c host/small_text.c)   # smaller speech bubbles
target_include_directories(test_bubble_size PRIVATE host)
target_link_libraries(test_bubble_size PRIVATE psprecomp)
add_test(NAME test_bubble_size COMMAND test_bubble_size)
add_executable(test_prompts tests/test_prompts.c host/prompts.c host/icons.c third_party/kenney/button_icons.c host/menu.c host/key_bind.c host/pad_bind.c host/menu_font.c host/framerate.c host/camera.c)   # button prompts
target_include_directories(test_prompts PRIVATE host)
target_link_libraries(test_prompts PRIVATE psprecomp)
add_test(NAME test_prompts COMMAND test_prompts)
add_executable(test_hud_size tests/test_hud_size.c host/hud_size.c host/bubble_size.c host/small_text.c)   # a smaller HUD
target_include_directories(test_hud_size PRIVATE host)
target_link_libraries(test_hud_size PRIVATE psprecomp)
add_test(NAME test_hud_size COMMAND test_hud_size)
add_executable(test_crash_memory tests/test_crash_memory.c host/crash_memory.c)   # the game's memory in a crash report
target_include_directories(test_crash_memory PRIVATE host)
target_link_libraries(test_crash_memory PRIVATE psprecomp)
add_test(NAME test_crash_memory COMMAND test_crash_memory)
if(WIN32)   # the snapshot key (STATUS 6aa): the Direct3D 11 renderer on the GPU, fed by the GE
    add_executable(test_d3d_snapshot tests/test_d3d_snapshot.c host/d3d11.c host/texture_pack.c host/texscale.c host/prompts.c host/icons.c host/pad_bind.c third_party/kenney/button_icons.c)
    target_compile_definitions(test_d3d_snapshot PRIVATE PSP2I_SNAPSHOT_TEST)
    target_include_directories(test_d3d_snapshot PRIVATE host)
    if(MSVC)
        target_link_libraries(test_d3d_snapshot PRIVATE psprecomp user32 d3d11 d3dcompiler dxguid)
    else()
        target_link_libraries(test_d3d_snapshot PRIVATE psprecomp user32 d3d11 d3dcompiler_47 dxguid)
    endif()
    add_test(NAME test_d3d_snapshot COMMAND test_d3d_snapshot)
    add_executable(test_depth_ties tests/test_depth_ties.c host/d3d11.c host/texture_pack.c host/texscale.c host/prompts.c host/icons.c host/pad_bind.c third_party/kenney/button_icons.c)   # text on a speech bubble
    target_include_directories(test_depth_ties PRIVATE host)
    if(MSVC)
        target_link_libraries(test_depth_ties PRIVATE psprecomp user32 d3d11 d3dcompiler dxguid)
    else()
        target_link_libraries(test_depth_ties PRIVATE psprecomp user32 d3d11 d3dcompiler_47 dxguid)
    endif()
    add_test(NAME test_depth_ties COMMAND test_depth_ties)
    add_executable(test_depth_ties_gl tests/test_depth_ties.c host/gl_ge.c host/gl_load.c host/gl_wgl.c host/ui_layer.c host/texture_pack.c host/texscale.c host/prompts.c host/icons.c host/pad_bind.c third_party/kenney/button_icons.c)   # the same in OpenGL
    target_compile_definitions(test_depth_ties_gl PRIVATE DEPTH_TIES_GL)
    target_include_directories(test_depth_ties_gl PRIVATE host)
    target_link_libraries(test_depth_ties_gl PRIVATE psprecomp user32 gdi32)
    add_test(NAME test_depth_ties_gl COMMAND test_depth_ties_gl)
endif()
if(NOT WIN32)   # Linux: libm and threads, as the game (psprecomp's math, the texture loader's threads)
    foreach(t test_menu test_achievements test_saves_import test_texture_pack test_save_list test_list_page test_effect_limit test_bubble_size test_prompts test_hud_size test_crash_memory)
        target_link_libraries(${t} PRIVATE Threads::Threads m)
    endforeach()
endif()

# The game, the tests and the tools above are our own code (../net/own_code.cmake); ENet is not. The kit's
# copy of the game's sources (below) takes the game's options.
get_property(_own DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(t IN LISTS _own)
    get_target_property(_type ${t} TYPE)
    if(_type MATCHES "EXECUTABLE|LIBRARY" AND NOT _type STREQUAL "INTERFACE_LIBRARY" AND NOT t MATCHES "^(psp2i_enet|psp2i_net)$")
        own_code(${t})
    endif()
endforeach()

# The build kit for building the game code on the player's PC (Zig only; cmake/zig-kit.cmake):
# cmake --build port\build-zig --target psp2i_kit -> port\build-zig\kit
# Linux: the Zig build (cmake/zig-linux-toolchain.cmake) makes the
# same kit for x86_64-linux-gnu.<PSP2I_GLIBC>, with the shared libraries the game loads.
set(PSP2I_ZIG_KIT OFF)
if((WIN32 AND NOT MSVC) OR (NOT WIN32 AND PSP2I_ZIG))
    set(PSP2I_ZIG_KIT ON)
endif()
if(PSP2I_ZIG_KIT)
    set(_kit_linux)
    if(NOT WIN32)
        set(_kit_solibs "$<TARGET_FILE:psp2i_atrac>")
        # path>name, as the licenses/ folder names them (psp2i_licenses below; SDL3; psp2i_atrac's own)
        set(_s ${CMAKE_CURRENT_SOURCE_DIR})
        set(_kit_licenses "${_s}/../LICENSE>PSP2I_Recomp-LICENSE.txt|${PSPRECOMP_DIR}/LICENSE>psprecomp-LICENSE.txt|${PSPRECOMP_DIR}/THIRD_PARTY.txt>psprecomp-THIRD_PARTY.txt|${_s}/third_party/xbr/LICENSE>xBR-Hyllian-LICENSE.txt|${_s}/../net/enet/LICENSE>ENet-LICENSE.txt|${_s}/third_party/xxhash/LICENSE>xxHash-LICENSE.txt|${_s}/third_party/stb/LICENSE>stb-LICENSE.txt|${_s}/third_party/recomp_achievements/LICENSE>RecompAchievements-LICENSE.txt|${_s}/third_party/recomp_achievements/third_party/rcheevos/LICENSE>rcheevos-LICENSE.txt|${_s}/third_party/recomp_achievements/third_party/cjson/LICENSE>cJSON-LICENSE.txt|${_s}/third_party/mplus/OFL.txt>MPLUS-Rounded-OFL.txt|${_s}/third_party/kenney/LICENSE.txt>Kenney-Input-Prompts-LICENSE.txt|$<TARGET_FILE_DIR:psp2i_atrac>/licenses>")
        if(PSP2I_WASM_PLUGINS)
            string(APPEND _kit_licenses "|${_s}/third_party/wamr/LICENSE>WAMR-LICENSE.txt|${_s}/third_party/wamr/core/iwasm/libraries/libc-wasi/sandboxed-system-primitives/src/LICENSE>WAMR-WASI-LICENSE.txt")
        endif()
        if(PSP2I_SDL3_TARGET)
            string(APPEND _kit_solibs "|$<TARGET_SONAME_FILE:${PSP2I_SDL3_TARGET}>")
            string(APPEND _kit_licenses "|${CMAKE_BINARY_DIR}/_deps/sdl3-src/SDL3-${PSP2I_SDL3_VERSION}/LICENSE.txt>SDL3-LICENSE.txt")
        endif()
        if(PSP2I_ZIG)   # Zig's runtime code (compiler-rt) is linked in
            get_filename_component(_zd "${PSP2I_ZIG}" DIRECTORY)
            string(APPEND _kit_licenses "|${_zd}/LICENSE>zig-LICENSE.txt")
        endif()
        set(_kit_linux -DLINUX=ON -DGLIBC=${PSP2I_GLIBC} "-DSOLIBS=${_kit_solibs}" "-DLICENSES=${_kit_licenses}")
    endif()
    set(_kit_libs "$<TARGET_FILE:psprecomp>|$<TARGET_FILE:psprecomp_crypto>|$<TARGET_FILE:psp2i_enet>|$<TARGET_FILE:psp2i_net>|$<TARGET_FILE:psp2i_ra>")
    if(PSP2I_WASM_PLUGINS)
        string(APPEND _kit_libs "|$<TARGET_FILE:psp2i_wasm>")
    endif()
    set(_kit_deps psprecomp psprecomp_crypto psp2i_enet psp2i_net psp2i_ra)
    if(PSP2I_WASM_PLUGINS)
        list(APPEND _kit_deps psp2i_wasm)
    endif()
    add_custom_target(psp2i_kit
        COMMAND ${CMAKE_COMMAND} -DBIN=${CMAKE_BINARY_DIR} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -DAR=${CMAKE_AR}
                -DKIT=${CMAKE_BINARY_DIR}/kit "-DLIBS=${_kit_libs}" -DRECOMP=$<TARGET_FILE:allegrexrecomp> -DZIG=${PSP2I_ZIG} ${_kit_linux}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/zig-kit.cmake
        DEPENDS allegrexrecomp ${_kit_deps}
        VERBATIM)
    if(NOT WIN32)
        add_dependencies(psp2i_kit psp2i_atrac psp2i_atrac_source)   # the kit copies its licenses/, the source zip included
        if(PSP2I_SDL3_TARGET)
            add_dependencies(psp2i_kit ${PSP2I_SDL3_TARGET})
        endif()
    endif()
endif()
# The kit's copy of our code: psp2i's sources without gen/, compiled the same way (Zig only), so the
# kit is made without the game code (no gen/ needed to build it).
if(PSP2I_ZIG_KIT)
    get_target_property(_psp2i_srcs psp2i SOURCES)
    set(_host_srcs)
    foreach(s IN LISTS _psp2i_srcs)
        if(NOT s MATCHES "(^|/)gen/")
            list(APPEND _host_srcs "${s}")
        endif()
    endforeach()
    add_library(psp2i_hostobj OBJECT ${_host_srcs})
    foreach(p INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
        get_target_property(v psp2i ${p})
        if(v)
            set_property(TARGET psp2i_hostobj PROPERTY ${p} "${v}")
        endif()
    endforeach()
    get_target_property(_inc psp2i_hostobj INCLUDE_DIRECTORIES)
    list(FILTER _inc EXCLUDE REGEX "/gen$")
    set_property(TARGET psp2i_hostobj PROPERTY INCLUDE_DIRECTORIES "${_inc}")
    target_link_libraries(psp2i_hostobj PRIVATE psprecomp psp2i_enet psp2i_net psp2i_ra)
    if(PSP2I_WASM_PLUGINS)
        target_link_libraries(psp2i_hostobj PRIVATE psp2i_wasm)
    endif()
    add_dependencies(psp2i_kit psp2i_hostobj)
endif()

# The Linux setup (installer/setup_linux.c): an SDL3 window in the
# menu's style; build_linux_setup.sh packs it into InfinityPlus1-Setup-linux.sh. And the test of its
# "Add to Steam" (installer/steam_shortcuts.c).
if(NOT WIN32 AND NOT ANDROID AND PSP2I_SDL3_TARGET)
    set(_inst ${CMAKE_CURRENT_SOURCE_DIR}/../installer)
    add_executable(plus1_setup ${_inst}/setup_linux.c ${_inst}/vcdiff.c ${_inst}/steam_shortcuts.c
        host/discs.c host/voices_make.c host/menu_font.c host/ui.c host/icons.c host/key_bind.c host/pad_bind.c
        third_party/mplus/mplus_rounded.c third_party/kenney/button_icons.c)
    target_include_directories(plus1_setup PRIVATE host ${_inst} ${PLUS1_VERSION_DIR})
    target_link_libraries(plus1_setup PRIVATE ${PSP2I_SDL3_TARGET} Threads::Threads m)
    set_target_properties(plus1_setup PROPERTIES OUTPUT_NAME InfinityPlus1-Setup BUILD_RPATH "\$ORIGIN" INSTALL_RPATH "\$ORIGIN")
    add_executable(test_steam_shortcuts ${_inst}/tests/test_steam_shortcuts.c ${_inst}/steam_shortcuts.c)
    target_include_directories(test_steam_shortcuts PRIVATE ${_inst})
    add_test(NAME test_steam_shortcuts COMMAND test_steam_shortcuts)
    own_code(plus1_setup test_steam_shortcuts)
endif()
