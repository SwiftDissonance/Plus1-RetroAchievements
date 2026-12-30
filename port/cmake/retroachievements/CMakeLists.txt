# RetroAchievements (host/achievements.c): the RecompAchievements SDK with rcheevos and cJSON,
# unchanged copies in third_party/recomp_achievements (its own sdk/CMakeLists.txt is the model for this file).
set(_ra ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/recomp_achievements)
set(_rc ${_ra}/third_party/rcheevos/src)
file(GLOB _rc_src CONFIGURE_DEPENDS ${_rc}/runtime/*.c ${_rc}/util/*.c ${_rc}/client/*.c ${_rc}/api/*.c)
add_library(psp2i_ra STATIC
    ${_ra}/src/rl_achievements.c ${_ra}/src/rl_ra.c ${_ra}/src/rl_ra_http.c
    ${_ra}/third_party/cjson/cJSON.c ${_rc_src}
    ${_rc}/hash/rc_hash.c ${_rc}/hash/rc_hash_rom.c ${_rc}/hash/rc_hash_disc.c ${_rc}/hash/rc_cdreader.c)
target_include_directories(psp2i_ra PUBLIC ${_ra}/include
    PRIVATE ${_ra}/third_party/rcheevos/include ${_rc} ${_ra}/third_party/cjson)
target_compile_definitions(psp2i_ra PRIVATE RC_DISABLE_LUA RL_ACH_WITH_RA RC_CLIENT_SUPPORTS_HASH RC_HASH_NO_ENCRYPTED RC_HASH_NO_ZIP)
if(MSVC)
    target_compile_options(psp2i_ra PRIVATE /W1)
endif()
if(WIN32)
    target_link_libraries(psp2i_ra PUBLIC winhttp)
else()   # libcurl is loaded at run time (dlopen)
    find_package(Threads REQUIRED)
    target_link_libraries(psp2i_ra PUBLIC Threads::Threads m ${CMAKE_DL_LIBS})
endif()
