# "InfinityPlus1 Server.exe": the server in a window (server_window.c), on the server library through
# server_iface.h (server_psp2i.c). Built with the server, as part of server/CMakeLists.txt:
#   cmake -S server -B server/build
#   cmake --build server/build --config Release      -> server/build/gui/Release/InfinityPlus1 Server.exe
# Nothing is downloaded: Windows' own libraries, and ENet from ../../net/enet.
if(NOT TARGET psp2i_server)
    message(FATAL_ERROR "Build the window with the server: cmake -S server -B server/build")
endif()

set(ICON ${CMAKE_CURRENT_SOURCE_DIR}/../../asset/server_icon.ico)
file(TO_CMAKE_PATH "${ICON}" ICON)
# the Drop tables page's Help: docs/drop-table-rows.md, built in (resource 2)
set(ROWS_DOC ${CMAKE_CURRENT_SOURCE_DIR}/../../docs/drop-table-rows.md)
file(TO_CMAKE_PATH "${ROWS_DOC}" ROWS_DOC)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/server_window.rc "1 ICON \"${ICON}\"\n2 RCDATA \"${ROWS_DOC}\"\n")
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/server_window.rc PROPERTIES OBJECT_DEPENDS "${ROWS_DOC}")

add_executable(psp2i_server_window WIN32 server_window.c server_psp2i.c
    ${CMAKE_CURRENT_BINARY_DIR}/server_window.rc server_window.manifest)
own_code(psp2i_server_window)
set_target_properties(psp2i_server_window PROPERTIES OUTPUT_NAME "InfinityPlus1 Server")
target_link_libraries(psp2i_server_window PRIVATE psp2i_server comctl32 comdlg32 shell32 iphlpapi dbghelp dwmapi uxtheme ws2_32)
if(MSVC)
    # its .pdb next to it puts file and line in a crash report
    target_compile_options(psp2i_server_window PRIVATE /W3 /O2 /utf-8 /Zi)
    target_compile_definitions(psp2i_server_window PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_options(psp2i_server_window PRIVATE /DEBUG /OPT:REF /OPT:ICF)
endif()
