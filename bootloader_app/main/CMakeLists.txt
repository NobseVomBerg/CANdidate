idf_component_register(SRCS "main.c" "bl_control.c" "bl_download.c" "bl_image.c" "selftest_steps.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES candidate_common co_port_esp32 esp_system esp_partition app_update bootloader_support
                                     esp_rom)

# co_selftest.c in co_port_esp32 calls selftest_app_run() of this component: keep it for the linker
if(CANDIDATE_SELFTEST)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,selftest_app_run")
endif()
