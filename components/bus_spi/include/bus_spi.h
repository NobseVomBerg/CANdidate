#pragma once

/* The shared SPI master bus of the modules (docs/modules/README.md): VSPI with DMA on the pins of the board profile
 * (BOARD_PIN_SPI_SCK / _MOSI / _MISO), created by the first call. Each module adds its device with its own chip select
 * (spi_bus_add_device(), esp_lcd_new_panel_io_spi()); the driver serialises the transactions of all devices. */

#include "driver/spi_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The host of the bus; the first call creates the bus, later calls return the result of the first */
esp_err_t bus_spi_get(spi_host_device_t *host);

#ifdef __cplusplus
}
#endif
