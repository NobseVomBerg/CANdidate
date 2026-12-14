# CANopenNode (submodule, read only) has no CMakeLists.txt: its sources are compiled here.
set(CO_DIR "${CMAKE_CURRENT_LIST_DIR}/../CANopenNode")

file(GLOB CO_301_SRCS "${CO_DIR}/301/*.c")
set(CO_SRCS
    "${CO_DIR}/CANopen.c"
    ${CO_301_SRCS}
    "${CO_DIR}/303/CO_LEDs.c"
    "${CO_DIR}/305/CO_LSSslave.c"
    "${CO_DIR}/storage/CO_storage.c")

# The OD of the app (OD.c / OD.h / od_layout.h) comes from CANDIDATE_OD_DIR (the app's od folder or the setup's), the
# stack switches (co_config_app.h) from CANDIDATE_CO_CONFIG_DIR, see cmake/candidate.cmake.
# IDF first runs this file in a separate "cmake -P" process to collect the requirements; variables of the app's CMakeLists.txt are not visible there, only in the real configuration run.
if(NOT CMAKE_SCRIPT_MODE_FILE AND (NOT CANDIDATE_OD_DIR OR NOT CANDIDATE_CO_CONFIG_DIR))
    message(FATAL_ERROR "CANDIDATE_OD_DIR or CANDIDATE_CO_CONFIG_DIR is not set (include cmake/candidate.cmake in the app)")
endif()

idf_component_register(
    SRCS "CO_driver_esp32.c" "co_app.c" "co_lss.c" "co_info.c" "co_store.c" "co_selftest.c" ${CO_SRCS} "${CANDIDATE_OD_DIR}/OD.c"
    INCLUDE_DIRS "." "${CO_DIR}" "${CANDIDATE_OD_DIR}" "${CANDIDATE_CO_CONFIG_DIR}"
    REQUIRES esp_driver_twai freertos candidate_common
    PRIV_REQUIRES esp_timer esp_system log esp_rom spi_flash bootloader_support)

# Third-party code: keep its warnings visible but do not fail the build on them.
set_source_files_properties(${CO_SRCS} "${CANDIDATE_OD_DIR}/OD.c" PROPERTIES COMPILE_OPTIONS "-Wno-error")

