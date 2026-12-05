idf_component_register(SRCS "main.c" "app_info.c" "app_led.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES candidate_common co_port_esp32 app_update esp_partition)
