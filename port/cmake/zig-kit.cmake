# The build kit: everything InfinityPlus1.exe needs that is NOT
# made from the game, prebuilt with Zig, so the setup can build the game code on the player's PC:
#   bin/allegrexrecomp.exe       emits the game code from the player's EBOOT (--parts N)
#   lib/libpsp2i_host.a          our host code (psp2i_hostobj: psp2i without gen/), linked whole
#   lib/lib*.a                   psprecomp's runtime, ENet, WAMR, ...
#   lib/psp2i_icon.res           the exe's icon resource
#   include/psprecomp/           the headers the generated code includes
#   inputs/                      the recompiler's inputs (hooks.txt, fixes.txt, ...)
#   link.rsp                     the link recipe (paths relative to the kit folder)
#   android/                     for the phone's game file (with -DZIG=): its id (GameAbi.cmake), and lib*.so that only
#                                name the libraries it takes its functions from on the phone
#   build_game.ps1               emit, compile the parts in parallel, link (Windows PowerShell, no Python)
# Run by the psp2i_kit target (port/CMakeLists.txt): cmake -DBIN= -DSRC= -DAR= -DKIT= -DLIBS= -DRECOMP= -P zig-kit.cmake
# LIBS: the static libraries, separated by "|". No file made from the game goes in: gen/ objects are left out.
# Linux (-DLINUX=ON): bin/allegrexrecomp, build_game.sh, glibc.txt (the
# glibc the game targets, -DGLIBC=), no icon, and SOLIBS ("|"): the shared libraries the game loads
# from its own folder (libSDL3.so.0, libpsp2i_atrac.so) in lib/, with LICENSES ("|") in licenses/.

foreach(v BIN SRC AR KIT LIBS RECOMP)
    if(NOT DEFINED ${v})
        message(FATAL_ERROR "zig-kit.cmake: ${v} not set")
    endif()
endforeach()
string(REPLACE "|" ";" LIBS "${LIBS}")

file(REMOVE_RECURSE "${KIT}")
file(MAKE_DIRECTORY "${KIT}/bin" "${KIT}/lib" "${KIT}/include" "${KIT}/inputs")

# Our host code: the psp2i objects, without the game code (gen/) and the icon resource.
if(LINUX)
    file(GLOB_RECURSE objs "${BIN}/CMakeFiles/psp2i_hostobj.dir/*.o")
else()
    file(GLOB_RECURSE objs "${BIN}/CMakeFiles/psp2i_hostobj.dir/*.obj")
endif()
list(FILTER objs EXCLUDE REGEX "/gen/")
if(NOT objs)
    message(FATAL_ERROR "zig-kit.cmake: no psp2i objects in ${BIN} (build psp2i_hostobj first)")
endif()
# Named from the build folder: with whole paths, a deep folder makes the line longer than cmd takes (8191).
set(short "")
foreach(o ${objs})
    file(RELATIVE_PATH o "${BIN}" "${o}")
    list(APPEND short "${o}")
endforeach()
execute_process(COMMAND "${AR}" rcs "${KIT}/lib/libpsp2i_host.a" ${short} WORKING_DIRECTORY "${BIN}" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "zig-kit.cmake: ar failed (${rc})")
endif()

set(rsp_libs "")
foreach(l ${LIBS})
    get_filename_component(n "${l}" NAME)
    file(COPY_FILE "${l}" "${KIT}/lib/${n}")
    string(APPEND rsp_libs "lib/${n}\n")
endforeach()
if(LINUX)
    file(COPY_FILE "${RECOMP}" "${KIT}/bin/allegrexrecomp")
    file(CHMOD "${KIT}/bin/allegrexrecomp" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    file(MAKE_DIRECTORY "${KIT}/licenses")
    string(REPLACE "|" ";" SOLIBS "${SOLIBS}")
    foreach(l ${SOLIBS})
        get_filename_component(n "${l}" NAME)   # libSDL3.so.0: the name the game loads, as a file
        file(REAL_PATH "${l}" r)
        file(COPY_FILE "${r}" "${KIT}/lib/${n}")
    endforeach()
    string(REPLACE "|" ";" LICENSES "${LICENSES}")
    foreach(l ${LICENSES})   # path>name; a folder with no name: its files as they are named
        string(FIND "${l}" ">" gt REVERSE)
        string(SUBSTRING "${l}" 0 ${gt} p)
        math(EXPR gt "${gt} + 1")
        string(SUBSTRING "${l}" ${gt} -1 n)
        if(IS_DIRECTORY "${p}")
            file(GLOB fs "${p}/*")
            file(COPY ${fs} DESTINATION "${KIT}/licenses")
        elseif(EXISTS "${p}")
            file(COPY_FILE "${p}" "${KIT}/licenses/${n}")
        else()
            message(WARNING "build kit: no licence file ${p}")
        endif()
    endforeach()
    file(WRITE "${KIT}/glibc.txt" "${GLIBC}\n")
else()
    file(COPY_FILE "${BIN}/CMakeFiles/psp2i_hostobj.dir/psp2i_icon.rc.res" "${KIT}/lib/psp2i_icon.res")
    file(COPY_FILE "${RECOMP}" "${KIT}/bin/allegrexrecomp.exe")
endif()
file(COPY "${SRC}/../psprecomp/include/psprecomp" DESTINATION "${KIT}/include")
foreach(f hooks.txt fixes.txt switches.txt fps30.txt siteload.txt)
    file(COPY_FILE "${SRC}/${f}" "${KIT}/inputs/${f}")
endforeach()
if(ZIG)
    include("${CMAKE_CURRENT_LIST_DIR}/GameAbi.cmake")
    psp2i_game_abi(abi "${SRC}")
    file(MAKE_DIRECTORY "${KIT}/android")
    file(WRITE "${KIT}/android/abi.txt" "${abi}")
    file(WRITE "${BIN}/plus1_stub.c" "void plus1_stub(void) {}\n")
    set(ENV{ZIG_GLOBAL_CACHE_DIR} "${BIN}/stubcache")
    set(ENV{ZIG_LOCAL_CACHE_DIR} "${BIN}/stubcache")
    foreach(n plus1 c m)
        execute_process(COMMAND "${ZIG}" cc -target aarch64-linux-musl -nostdlib -shared -s "-Wl,-soname,lib${n}.so"
                                "${BIN}/plus1_stub.c" -o "${KIT}/android/lib${n}.so" RESULT_VARIABLE rc)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "zig-kit.cmake: android/lib${n}.so failed (${rc})")
        endif()
    endforeach()
endif()
if(LINUX)
    file(COPY_FILE "${SRC}/cmake/zig-kit-build_game.sh" "${KIT}/build_game.sh")
    file(CHMOD "${KIT}/build_game.sh" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    # The Linux link recipe: as port/CMakeLists.txt links psp2i on Linux (Threads, m, dl). SDL3 and the
    # decoder are loaded at run time from the game's folder, so they are not linked.
    file(WRITE "${KIT}/link.rsp"
"-Wl,--whole-archive
lib/libpsp2i_host.a
-Wl,--no-whole-archive
${rsp_libs}-lpthread
-lm
-ldl
")
    message(STATUS "build kit: ${KIT}")
    return()
endif()
file(COPY_FILE "${SRC}/cmake/zig-kit-build_game.ps1" "${KIT}/build_game.ps1")

# The link recipe: the same options and libraries as the CMake Zig build (port/CMakeLists.txt,
# its "elseif(WIN32)" branch, and the libraries' own link libraries). Keep the two in step.
file(WRITE "${KIT}/link.rsp"
"-Wl,--stack,16777216
-Wl,--subsystem,windows
lib/psp2i_icon.res
-Wl,--whole-archive
lib/libpsp2i_host.a
-Wl,--no-whole-archive
${rsp_libs}-lbcrypt
-luser32
-lgdi32
-ldbghelp
-lwinmm
-ld3d11
-ld3dcompiler_47
-ldxguid
-lsecur32
-lcrypt32
-lws2_32
-lwinhttp
-lole32
-ladvapi32
-lshell32
-lshlwapi
-lversion
-lntdll
-lapi-ms-win-core-path-l1-1-0
")
message(STATUS "build kit: ${KIT}")
