# InfinityPlus1_Setup.exe: the setup program (setup.c) and the packer that appends the built game to
# it (pack.c). build_setup_exe.bat at the top builds this and runs the packer.
cmake_minimum_required(VERSION 3.16)
project(psp2i_setup C)

if(NOT WIN32)
    message(FATAL_ERROR "The setup program is Windows only")
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/../port/cmake/Version.cmake)   # ../VERSION -> plus1_version.h

set(HOST ${CMAKE_CURRENT_SOURCE_DIR}/../port/host)
set(ICON ${CMAKE_CURRENT_SOURCE_DIR}/../asset/icon.ico)
file(TO_CMAKE_PATH "${ICON}" ICON)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/setup.rc "1 ICON \"${ICON}\"\n")

if(MSVC)
    add_compile_options(/W3 /O2 /utf-8)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    # one exe with no runtime DLLs to carry
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

add_executable(psp2i_setup WIN32 setup.c vcdiff.c ${HOST}/discs.c ${HOST}/voices_make.c
    ${CMAKE_CURRENT_BINARY_DIR}/setup.rc setup.manifest)
target_include_directories(psp2i_setup PRIVATE ${HOST} ${CMAKE_CURRENT_SOURCE_DIR} ${PLUS1_VERSION_DIR})
target_link_libraries(psp2i_setup PRIVATE comctl32 comdlg32 shell32 ole32 uuid cabinet advapi32 dwmapi uxtheme)

add_executable(psp2i_pack pack.c ${HOST}/discs.c)
target_include_directories(psp2i_pack PRIVATE ${HOST} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(psp2i_pack PRIVATE cabinet)
