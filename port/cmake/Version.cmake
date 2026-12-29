# The release's name, for the logs and the setups: the one line of VERSION at the repository root.
# Including this writes plus1_version.h (PLUS1_VERSION, a string) into PLUS1_VERSION_DIR; a target that
# shows the version adds that folder to its include directories. A changed VERSION configures again, and
# the changed header rebuilds the files that include it. No VERSION, or an empty one, stops the build.
get_filename_component(_vf "${CMAKE_CURRENT_LIST_DIR}/../../VERSION" ABSOLUTE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_vf}")
if(NOT EXISTS "${_vf}")
    message(FATAL_ERROR "No ${_vf}: it must hold the release's name on one line, for example Plus2")
endif()
file(READ "${_vf}" PLUS1_VERSION)
string(STRIP "${PLUS1_VERSION}" PLUS1_VERSION)
if(PLUS1_VERSION STREQUAL "")
    message(FATAL_ERROR "${_vf} is empty: it must hold the release's name on one line, for example Plus2")
endif()
# at most 16 characters, for the setup windows: the name and the build date show whole there
string(LENGTH "${PLUS1_VERSION}" _vl)
if(NOT PLUS1_VERSION MATCHES "^[A-Za-z0-9._+-]+$" OR _vl GREATER 16)
    message(FATAL_ERROR "${_vf} holds \"${PLUS1_VERSION}\": it must be one line of at most 16 letters, digits, or . _ + -")
endif()
set(PLUS1_VERSION_DIR "${CMAKE_CURRENT_BINARY_DIR}/version")
# (written only when it changes)
file(GENERATE OUTPUT "${PLUS1_VERSION_DIR}/plus1_version.h" CONTENT "#define PLUS1_VERSION \"${PLUS1_VERSION}\"\n")
message(STATUS "Version: ${PLUS1_VERSION}")
