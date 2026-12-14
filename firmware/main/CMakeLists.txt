# PRIV_REQUIRES names every module (components/mod_*): modules.c calls the hooks of those the setup switches on
idf_component_register(SRCS "main.c" "app_update.c" "app_led.c" "app_fault.c" "modules.c" "selftest_steps.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES candidate_common co_port_esp32 esp_system esp_timer app_update mod_display)

# co_selftest.c in co_port_esp32 calls selftest_app_run() of this component: keep it for the linker
if(CANDIDATE_SELFTEST)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,selftest_app_run")
endif()
