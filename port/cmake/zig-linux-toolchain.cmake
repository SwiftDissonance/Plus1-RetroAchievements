# Build for Linux with Zig (zig cc / zig c++, Clang inside) for x86_64-linux-gnu.<glibc>:
# binaries that run on glibc 2.28 and newer whatever
# distribution builds them. The server and the game use it; the gcc/clang builds stay as they are.
#
#   cmake -G Ninja -S <port or server> -B <build> -DCMAKE_TOOLCHAIN_FILE=<repo>/port/cmake/zig-linux-toolchain.cmake
#
# PSP2I_ZIG: a zig of the pinned release. Default: the kit's zig-x86_64-linux-<version>.tar.xz
# (cmake/Deps.cmake: deps/ or PSP2I_DEPS, SHA-256 checked, never downloaded on Linux), unpacked
# into the build folder. PSP2I_GLIBC: the glibc version to target (default 2.28). Zig's caches stay
# inside the build folder (ZIG_GLOBAL_CACHE_DIR, ZIG_LOCAL_CACHE_DIR), never in the home folder.
#
# MIT License (see LICENSE at the repository root).

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# the build's top folder, also from inside try_compile's scratch folders
set(_top "${CMAKE_BINARY_DIR}")
if(_top MATCHES "/CMakeFiles/CMakeScratch/")
    string(REGEX REPLACE "/CMakeFiles/CMakeScratch/.*" "" _top "${_top}")
endif()

if(NOT PSP2I_ZIG)
    set(PSP2I_ZIG "$ENV{PSP2I_ZIG}")
endif()
if(NOT PSP2I_ZIG)
    include("${CMAKE_CURRENT_LIST_DIR}/Deps.cmake")
    set(_zdir "${_top}/zig-kit")
    set(PSP2I_ZIG "${_zdir}/zig-x86_64-linux-${PSP2I_ZIG_VERSION}/zig")
    if(NOT EXISTS "${PSP2I_ZIG}")
        psp2i_dep("zig-x86_64-linux-${PSP2I_ZIG_VERSION}.tar.xz" _ztar)
        if(NOT _ztar)
            message(FATAL_ERROR "Zig: no zig-x86_64-linux-${PSP2I_ZIG_VERSION}.tar.xz in the offline kit (see the message above), and no PSP2I_ZIG")
        endif()
        file(ARCHIVE_EXTRACT INPUT "${_ztar}" DESTINATION "${_zdir}")
        message(STATUS "Zig: ${PSP2I_ZIG_VERSION} unpacked into ${_zdir}")
    endif()
endif()
if(NOT EXISTS "${PSP2I_ZIG}")
    message(FATAL_ERROR "Zig not found: ${PSP2I_ZIG} (set PSP2I_ZIG)")
endif()
set(PSP2I_ZIG "${PSP2I_ZIG}" CACHE FILEPATH "zig for the Zig build" FORCE)
if(NOT PSP2I_GLIBC)
    set(PSP2I_GLIBC "$ENV{PSP2I_GLIBC}")
endif()
if(NOT PSP2I_GLIBC)
    set(PSP2I_GLIBC 2.28)
endif()
set(PSP2I_GLIBC "${PSP2I_GLIBC}" CACHE STRING "The glibc version the Zig build targets" FORCE)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES PSP2I_ZIG PSP2I_GLIBC)

# Small wrappers (CMake wants one program per tool), written into the build folder.
set(_zt "${_top}/zigtools")
set(_target "x86_64-linux-gnu.${PSP2I_GLIBC}")
foreach(_t "cc;cc -target ${_target}" "c++;c++ -target ${_target}" "ar;ar" "ranlib;ranlib")
    list(GET _t 0 _name)
    list(GET _t 1 _cmd)
    set(_w "${_zt}/zig-${_name}")
    set(_body "#!/bin/sh\nexport ZIG_GLOBAL_CACHE_DIR=\"${_zt}/cache\" ZIG_LOCAL_CACHE_DIR=\"${_zt}/cache\"\nexec \"${PSP2I_ZIG}\" ${_cmd} \"$@\"\n")
    set(_old "")
    if(EXISTS "${_w}")
        file(READ "${_w}" _old)
    endif()
    if(NOT _old STREQUAL _body)
        file(WRITE "${_w}" "${_body}")
        file(CHMOD "${_w}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    endif()
endforeach()

set(CMAKE_C_COMPILER "${_zt}/zig-cc")
set(CMAKE_CXX_COMPILER "${_zt}/zig-c++")
set(CMAKE_AR "${_zt}/zig-ar" CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB "${_zt}/zig-ranlib" CACHE FILEPATH "" FORCE)

# The system's libraries (SDL3 looks up X11's, ALSA's... to load them at run time): Zig does not tell
# CMake the multiarch folder of Debian and Ubuntu, so it is named here when it exists (Arch-style
# systems, SteamOS included, keep them in /usr/lib, searched anyway).
if(EXISTS "/usr/lib/${CMAKE_SYSTEM_PROCESSOR}-linux-gnu")
    set(CMAKE_LIBRARY_ARCHITECTURE "${CMAKE_SYSTEM_PROCESSOR}-linux-gnu")
endif()
