idf_component_register(SRCS "persist.c" "version.c" "board.c" "fwstate.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_app_format
                       PRIV_REQUIRES nvs_flash esp_driver_gpio esp_hw_support app_update esp_partition bootloader_support)