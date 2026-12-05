# Shared by both apps. Include it in the app's CMakeLists.txt before project.cmake.
#
#   idf.py -C <app> -D BOARD=<name> [-D CANDIDATE_SELFTEST=1] build

if(NOT BOARD)
    set(BOARD d1mini32)
endif()

get_filename_component(CANDIDATE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

if(NOT EXISTS "${CANDIDATE_ROOT}/boards/${BOARD}.defaults")
    message(FATAL_ERROR "Unknown board '${BOARD}': boards/${BOARD}.defaults does not exist")
endif()

set(SDKCONFIG_DEFAULTS
    "${CANDIDATE_ROOT}/cmake/common.defaults"
    "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.defaults"
    "${CANDIDATE_ROOT}/boards/${BOARD}.defaults")
if(CANDIDATE_SELFTEST)
    list(APPEND SDKCONFIG_DEFAULTS "${CANDIDATE_ROOT}/boards/selftest.defaults")
endif()

set(EXTRA_COMPONENT_DIRS
    "${CANDIDATE_ROOT}/components/candidate_common"
    "${CANDIDATE_ROOT}/components/co_port_esp32")

# Object dictionary of the app (OD.c / OD.h), compiled by co_port_esp32.
set(CANDIDATE_OD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/od")
