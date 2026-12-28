# SDL3.dll for controllers and sound, without a local prebuilt.
#
# host/input_sdl.c and host/audio_sdl.c load SDL3.dll at run time and declare
# the few SDL3 functions they use themselves, so the build needs neither SDL
# headers nor an import library -- only the DLL to ship, and any SDL 3.x works
# (the SDL3 ABI is stable within the major version).
#
# psp2i_fetch_sdl3(<out-var>) sets <out-var> to an SDL3.dll path:
#   1. PSP2I_SDL3_DLL, if set (a specific DLL you want to ship);
#   2. else the pinned official release, SDL3-<PSP2I_SDL3_VERSION>-win32-x64.zip
#      (libsdl-org/SDL), from the offline kit or downloaded into it, SHA-256
#      checked (cmake/Deps.cmake), unpacked into the build tree;
#   3. else ../SDL3.dll if present, else empty (controllers and sound off,
#      the game still runs).

include(${CMAKE_CURRENT_LIST_DIR}/Deps.cmake)

set(PSP2I_SDL3_DLL "" CACHE FILEPATH "SDL3.dll to ship; empty = the pinned official release (cmake/Deps.cmake)")

function(psp2i_fetch_sdl3 out)
    if(PSP2I_SDL3_DLL AND EXISTS "${PSP2I_SDL3_DLL}")
        set(${out} "${PSP2I_SDL3_DLL}" PARENT_SCOPE)
        return()
    endif()
    set(dir "${CMAKE_BINARY_DIR}/_deps/sdl3")
    set(dll "${dir}/SDL3.dll")
    # (older builds kept the download as _deps/sdl3/sdl3.zip: taken into the kit if it is this release)
    psp2i_dep("SDL3-${PSP2I_SDL3_VERSION}-win32-x64.zip" zip SEED "${dir}/sdl3.zip")
    if(zip)
        set(have "")
        if(EXISTS "${dir}/VERSION")
            file(STRINGS "${dir}/VERSION" have LIMIT_COUNT 1)
        endif()
        if(NOT EXISTS "${dll}" OR NOT have STREQUAL "${PSP2I_SDL3_VERSION}" OR NOT EXISTS "${dir}/LICENSE.txt")
            file(REMOVE_RECURSE "${dir}/x")
            file(ARCHIVE_EXTRACT INPUT "${zip}" DESTINATION "${dir}/x" TOUCH)   # TOUCH: some drives refuse the archive timestamps
            file(GLOB_RECURSE found "${dir}/x/SDL3.dll")
            if(found)
                list(GET found 0 f)
                file(COPY_FILE "${f}" "${dll}")
                file(GLOB_RECURSE lic "${dir}/x/LICENSE.txt")      # SDL's licence, for licenses/ (port/CMakeLists.txt)
                if(lic)
                    list(GET lic 0 l)
                    file(COPY_FILE "${l}" "${dir}/LICENSE.txt")
                endif()
                file(WRITE "${dir}/VERSION" "${PSP2I_SDL3_VERSION}\n")
                message(STATUS "SDL3: ${PSP2I_SDL3_VERSION} -> ${dll}")
            endif()
            file(REMOVE_RECURSE "${dir}/x")
        endif()
        if(EXISTS "${dll}")
            set(${out} "${dll}" PARENT_SCOPE)
            return()
        endif()
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../SDL3.dll")
        message(STATUS "SDL3: using ../SDL3.dll")
        set(${out} "${CMAKE_CURRENT_SOURCE_DIR}/../SDL3.dll" PARENT_SCOPE)
    else()
        message(WARNING "SDL3: no SDL3.dll (see the offline kit message above). The game runs without controllers and SDL sound.")
        set(${out} "" PARENT_SCOPE)
    endif()
endfunction()

# Linux: SDL3 built from its pinned source release,
# SDL3-<PSP2I_SDL3_VERSION>.tar.gz, from the offline kit or downloaded into it (SHA-256 checked,
# cmake/Deps.cmake). Shared, as on Windows: the game loads libSDL3.so.0 from its own folder at
# run time (host/sdl_dyn.h). psp2i_build_sdl3_linux(<out-var>) sets <out-var> to the SDL3
# target (SDL3-shared), or empty without the source (no window, controllers or SDL sound).
function(psp2i_build_sdl3_linux out)
    set(${out} "" PARENT_SCOPE)
    psp2i_dep("SDL3-${PSP2I_SDL3_VERSION}.tar.gz" tgz)
    if(NOT tgz)
        message(WARNING "SDL3: no SDL3-${PSP2I_SDL3_VERSION}.tar.gz (see the offline kit message above): no window, controllers or SDL sound")
        return()
    endif()
    set(dir "${CMAKE_BINARY_DIR}/_deps/sdl3-src")
    set(src "${dir}/SDL3-${PSP2I_SDL3_VERSION}")
    if(NOT EXISTS "${src}/CMakeLists.txt")
        file(ARCHIVE_EXTRACT INPUT "${tgz}" DESTINATION "${dir}" TOUCH)
    endif()
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory("${src}" "${CMAKE_BINARY_DIR}/_deps/sdl3-build" EXCLUDE_FROM_ALL)
    message(STATUS "SDL3: ${PSP2I_SDL3_VERSION} from source -> libSDL3.so.0 next to the game")
    set(${out} SDL3-shared PARENT_SCOPE)
endfunction()
