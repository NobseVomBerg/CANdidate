# The shared SPI master bus of the modules (docs/modules/README.md), FW only: cmake/candidate.cmake adds
# components/bus_* to the FW build, the BL never sees it. A module that attaches a device selects CANDIDATE_BUS_SPI in
# its Kconfig and lists esp_driver_spi in its own PRIV_REQUIRES (bus_spi.h includes driver/spi_master.h). Without such a
# module the component has no source, and ESP-IDF ignores the PRIV_REQUIRES of a component without sources: the
# reference FW links as without it.
set(srcs)
if(CONFIG_CANDIDATE_BUS_SPI)
    set(srcs "bus_spi.c")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES candidate_common esp_driver_gpio esp_driver_spi)
