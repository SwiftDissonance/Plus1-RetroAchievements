# The ∞+1 server: a library (psp2i_server), the console program (target psp2i-server, the file
# infinityplus1-server) and its tests.
#   cmake -S server -B server/build && cmake --build server/build --config Release
#   ctest --test-dir server/build -C Release --output-on-failure
# Portable C (Windows now, Linux next). Nothing is downloaded: ENet is in ../net/enet.
cmake_minimum_required(VERSION 3.16)
project(psp2i_server C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
# One exe each with no runtime DLLs to carry (the server window links the library too).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

include(${CMAKE_CURRENT_SOURCE_DIR}/../net/CMakeLists.txt)

add_library(psp2i_server STATIC
    src/server.c
    src/index.c
    src/rooms.c
    src/content.c
    src/screens.c
    src/admin.c
    src/rates.c
    src/mail.c
    src/plugins.c
    src/guard.c
    src/accounts.c
    src/gamedata.c
    src/spawn.c
    src/droptables.c
    src/web.c
    src/lan.c
    src/makedata.c
    ${CMAKE_CURRENT_BINARY_DIR}/web_assets.c)
target_include_directories(psp2i_server PUBLIC include)
# The web panel's page (server/web), built in: nothing is read from disk at run time.
set(WEB_FILES index.html app.js app.css)
set(WEB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/web)
list(TRANSFORM WEB_FILES PREPEND ${WEB_DIR}/ OUTPUT_VARIABLE WEB_DEPS)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/web_assets.c
    COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/web_assets.c -DDIR=${WEB_DIR} -DFILES=index.html,app.js,app.css
            -P ${WEB_DIR}/embed.cmake
    DEPENDS ${WEB_DEPS} ${WEB_DIR}/embed.cmake
    COMMENT "Building the web panel's page in")
# stb_image (public domain, vendored for the game) reads the lobby screens' pictures.
target_include_directories(psp2i_server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../port/third_party/stb)
# (and its inflate unpacks the game's archives: src/gamedata.c)
target_link_libraries(psp2i_server PUBLIC psp2i_enet psp2i_net)
if(WIN32)
    target_link_libraries(psp2i_server PUBLIC psapi)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(psp2i_server PUBLIC Threads::Threads)   # makedata.c's worker
    target_link_libraries(psp2i_server PUBLIC m)   # floor() in rates.c: gcc inlines it, clang calls libm
endif()

# The server's own icon (the user's artwork), so it can be told from the game on the taskbar.
if(WIN32)
    file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../asset/server_icon.ico" SERVER_ICON)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/server_console.rc "1 ICON \"${SERVER_ICON}\"\n")
endif()
add_executable(psp2i-server console/main.c
    $<$<BOOL:${WIN32}>:${CMAKE_CURRENT_BINARY_DIR}/server_console.rc>)
target_link_libraries(psp2i-server PRIVATE psp2i_server)
set_target_properties(psp2i-server PROPERTIES OUTPUT_NAME infinityplus1-server)

# The game's data from a disc image (item names, drop tables; a research unpacker).
add_executable(psp2i-gamedata tools/gamedata_tool.c)
target_link_libraries(psp2i-gamedata PRIVATE psp2i_server)
set_target_properties(psp2i-gamedata PROPERTIES OUTPUT_NAME infinityplus1-gamedata)

add_executable(server_tests tests/test_server.c tests/sim.c)
target_link_libraries(server_tests PRIVATE psp2i_server)
if(WIN32)   # the window's server loop too (gui/server_psp2i.c, without the window)
    target_sources(server_tests PRIVATE gui/server_psp2i.c)
endif()

# The stress run: many simulated players against a running server.
add_executable(server_load tests/load.c)
target_link_libraries(server_load PRIVATE psp2i_enet psp2i_net)

# The flood check (docs/server-admin.md, "Protection"): a misbehaving client against a running server.
add_executable(server_flood tests/flood.c)
target_link_libraries(server_flood PRIVATE psp2i_enet psp2i_net)

if(MSVC)
    foreach(t psp2i_server psp2i-server psp2i-gamedata server_tests server_load server_flood psp2i_net)
        target_compile_definitions(${t} PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(${t} PRIVATE /W3)
    endforeach()
else()
    foreach(t psp2i_server psp2i-server psp2i-gamedata server_tests server_load server_flood psp2i_net)
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endforeach()
endif()

own_code(psp2i_server psp2i-server psp2i-gamedata server_tests server_load server_flood)

# "InfinityPlus1 Server.exe": the server in a window (gui/), on this library.
if(WIN32)
    add_subdirectory(gui)
endif()

enable_testing()
add_test(NAME server_tests COMMAND server_tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
