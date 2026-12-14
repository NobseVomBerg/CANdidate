# Module display (docs/modules/display.md). Its sources compile only when a setup switches the module on; without it
# the component holds the Kconfig and the header. The requirements stay private: ESP-IDF ignores the PRIV_REQUIRES of a
# component without sources, so the reference FW, whose firmware/main requires every module, links as without it.
# od/display.xdd is the OD fragment (tools/od_export.py).
set(srcs)
if(CONFIG_CANDIDATE_DISPLAY_ENABLE)
    set(srcs "display.c" "font8x8.c")
    if(CONFIG_CANDIDATE_DISPLAY_ILI9341)
        list(APPEND srcs "panel_ili9341.c")
    endif()
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES bus_spi candidate_common co_port_esp32 esp_driver_gpio esp_driver_ledc
                                     esp_driver_spi esp_lcd)
