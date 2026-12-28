# The network code shared by the server and the game's client layer:
#   psp2i_enet  ENet 1.3.18 (MIT, vendored unchanged in enet/, see enet/README.psp2i)
#   psp2i_net   the PSP2i protocol's codec (proto.c)
# Nothing is downloaded: everything is in this folder.
cmake_minimum_required(VERSION 3.16)

if(NOT TARGET psp2i_enet)
    add_library(psp2i_enet STATIC
        ${CMAKE_CURRENT_LIST_DIR}/enet/callbacks.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/compress.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/host.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/list.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/packet.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/peer.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/protocol.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/unix.c
        ${CMAKE_CURRENT_LIST_DIR}/enet/win32.c)
    target_include_directories(psp2i_enet PUBLIC ${CMAKE_CURRENT_LIST_DIR}/enet/include)
    if(WIN32)
        target_link_libraries(psp2i_enet PUBLIC ws2_32 winmm)
        target_compile_definitions(psp2i_enet PRIVATE _WINSOCK_DEPRECATED_NO_WARNINGS)
    else()
        # What ENet's own build would find on Linux (glibc).
        target_compile_definitions(psp2i_enet PRIVATE HAS_FCNTL=1 HAS_POLL=1 HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1
            HAS_INET_PTON=1 HAS_INET_NTOP=1 HAS_MSGHDR_FLAGS=1 HAS_SOCKLEN_T=1 HAS_GETHOSTBYNAME_R=1
            HAS_GETHOSTBYADDR_R=1)
    endif()
    if(MSVC)
        target_compile_options(psp2i_enet PRIVATE /W1)
    endif()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/own_code.cmake)

if(NOT TARGET psp2i_net)
    # proto.c: the codec; crypto.c: SHA-256, HMAC, PBKDF2 and the account login (our own code)
    add_library(psp2i_net STATIC ${CMAKE_CURRENT_LIST_DIR}/proto.c ${CMAKE_CURRENT_LIST_DIR}/crypto.c)
    own_code(psp2i_net)
    target_include_directories(psp2i_net PUBLIC ${CMAKE_CURRENT_LIST_DIR})
    if(WIN32)
        target_link_libraries(psp2i_net PUBLIC bcrypt)   # BCryptGenRandom: the system's random bytes
    endif()
endif()
