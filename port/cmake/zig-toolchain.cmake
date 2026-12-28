# Build the Windows port with Zig (zig cc / zig c++, Clang inside) for x86_64-windows-gnu.
# The MSVC build (port\build) is unchanged.
#
#   cmake -G Ninja -S port -B port\build-zig -DCMAKE_TOOLCHAIN_FILE=port\cmake\zig-toolchain.cmake -DPSP2I_ZIG=<zig.exe>
#
# PSP2I_ZIG: the zig.exe of the pinned release (default: deps\zig\zig-x86_64-windows-0.17.1\zig.exe).
# Zig's caches stay inside the build folder (ZIG_GLOBAL_CACHE_DIR, ZIG_LOCAL_CACHE_DIR), never in
# the user's profile.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT PSP2I_ZIG)
    set(PSP2I_ZIG "$ENV{PSP2I_ZIG}")
endif()
if(NOT PSP2I_ZIG)
    get_filename_component(PSP2I_ZIG "${CMAKE_CURRENT_LIST_DIR}/../../deps/zig/zig-x86_64-windows-0.17.1/zig.exe" ABSOLUTE)
endif()
if(NOT EXISTS "${PSP2I_ZIG}")
    message(FATAL_ERROR "Zig not found: ${PSP2I_ZIG} (set PSP2I_ZIG)")
endif()
set(PSP2I_ZIG "${PSP2I_ZIG}" CACHE FILEPATH "zig.exe for the Zig build" FORCE)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES PSP2I_ZIG)

# Small wrappers (CMake wants one program per tool), written into the build folder.
set(_zt "${CMAKE_BINARY_DIR}/zigtools")
if(CMAKE_BINARY_DIR MATCHES "/CMakeFiles/CMakeScratch/")
    string(REGEX REPLACE "/CMakeFiles/CMakeScratch/.*" "" _top "${CMAKE_BINARY_DIR}")
    set(_zt "${_top}/zigtools")
endif()
file(TO_NATIVE_PATH "${PSP2I_ZIG}" _zig)
file(TO_NATIVE_PATH "${_zt}/cache" _zcache)
foreach(_t "cc;cc -target x86_64-windows-gnu" "c++;c++ -target x86_64-windows-gnu" "ar;ar" "ranlib;ranlib" "rc;rc")
    list(GET _t 0 _name)
    list(GET _t 1 _cmd)
    if(NOT EXISTS "${_zt}/zig-${_name}.cmd")
        file(WRITE "${_zt}/zig-${_name}.cmd"
"@echo off\r\nset \"ZIG_GLOBAL_CACHE_DIR=${_zcache}\"\r\nset \"ZIG_LOCAL_CACHE_DIR=${_zcache}\"\r\n\"${_zig}\" ${_cmd} %*\r\n")
    endif()
endforeach()

set(CMAKE_C_COMPILER "${_zt}/zig-cc.cmd")
set(CMAKE_CXX_COMPILER "${_zt}/zig-c++.cmd")
set(CMAKE_AR "${_zt}/zig-ar.cmd" CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB "${_zt}/zig-ranlib.cmd" CACHE FILEPATH "" FORCE)
set(CMAKE_RC_COMPILER "${_zt}/zig-rc.cmd")
