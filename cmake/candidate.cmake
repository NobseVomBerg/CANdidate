# Shared by both apps. The app's CMakeLists.txt sets CANDIDATE_APP (bl or fw) and includes this file before
# project.cmake.
#
#   idf.py -C <app> -D BOARD=<name> [-D CANDIDATE_SELFTEST=1] build
#   idf.py -C firmware -B build_<setup> -D SDKCONFIG=build_<setup>/sdkconfig -D BOARD=<name> -D SETUP=<setup> build

if(NOT CANDIDATE_APP STREQUAL "bl" AND NOT CANDIDATE_APP STREQUAL "fw")
    message(FATAL_ERROR "Set CANDIDATE_APP to bl or fw in the app's CMakeLists.txt before including cmake/candidate.cmake")
endif()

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

# Object dictionary of the app (OD.c / OD.h / od_layout.h), compiled by co_port_esp32; a setup has its own (below).
# The stack switches (co_config_app.h) stay with the app.
set(CANDIDATE_OD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/od")
set(CANDIDATE_CO_CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/config")

# The partition the app image is checked against (components/candidate_common/project_include.cmake)
if(CANDIDATE_APP STREQUAL "fw")
    set(CANDIDATE_APP_PARTITION ota_0)
else()
    set(CANDIDATE_APP_PARTITION factory)
endif()

# Modules, the buses they share and setups are FW only (docs/modules/README.md). Every module and bus component is in
# the FW build, so its Kconfig exists; a setup switches modules on and brings the OD made for them. A module or bus
# component compiles nothing while no module of the setup needs it, so the reference FW links as without them.
if(CANDIDATE_APP STREQUAL "fw")
    file(GLOB CANDIDATE_MODULE_DIRS LIST_DIRECTORIES true "${CANDIDATE_ROOT}/components/bus_*"
        "${CANDIDATE_ROOT}/components/mod_*")
    list(APPEND EXTRA_COMPONENT_DIRS ${CANDIDATE_MODULE_DIRS})
endif()

if(SETUP)
    if(NOT CANDIDATE_APP STREQUAL "fw")
        message(FATAL_ERROR "SETUP is for the FW only: the BL never takes a module")
    endif()
    if(NOT SETUP MATCHES "^[a-z][a-z0-9_]*$" OR SETUP STREQUAL "selftest"
       OR NOT EXISTS "${CANDIDATE_ROOT}/setups/${SETUP}.defaults")
        message(FATAL_ERROR "Unknown setup '${SETUP}': setups/${SETUP}.defaults does not exist")
    endif()
    # An sdkconfig keeps the values it has: a setup builds in build_<setup> with an sdkconfig of its own there.
    get_filename_component(CANDIDATE_BUILD_NAME "${CMAKE_BINARY_DIR}" NAME)
    get_filename_component(CANDIDATE_SDKCONFIG_DIR "${SDKCONFIG}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(CANDIDATE_SDKCONFIG_DIR "${CANDIDATE_SDKCONFIG_DIR}" DIRECTORY)
    get_filename_component(CANDIDATE_SDKCONFIG_DIR "${CANDIDATE_SDKCONFIG_DIR}" NAME)
    if(NOT SDKCONFIG OR NOT CANDIDATE_BUILD_NAME STREQUAL "build_${SETUP}"
       OR NOT CANDIDATE_SDKCONFIG_DIR STREQUAL "build_${SETUP}")
        message(FATAL_ERROR "Setup '${SETUP}' builds in build_${SETUP} with its own sdkconfig: "
            "idf.py -B build_${SETUP} -D SDKCONFIG=build_${SETUP}/sdkconfig -D SETUP=${SETUP} build")
    endif()
    list(APPEND SDKCONFIG_DEFAULTS "${CANDIDATE_ROOT}/setups/${SETUP}.defaults")
    set(CANDIDATE_OD_DIR "${CANDIDATE_ROOT}/setups/${SETUP}/od")
    if(NOT EXISTS "${CANDIDATE_OD_DIR}/OD.c")
        message(FATAL_ERROR "setups/${SETUP}/od/OD.c is missing: run python tools/od_export.py firmware --setup ${SETUP}")
    endif()
endif()
