/*
 * The shared SPI master bus of the modules (docs/modules/README.md) on esp_driver_spi. Compiled only when a module
 * selects CANDIDATE_BUS_SPI.
 */

#include "bus_spi.h"

#include <stdbool.h>
#include <sys/lock.h>

#include "driver/gpio.h"
#include "esp_log.h"

#include "board.h"

#if BOARD_PIN_SPI_SCK < 0 || BOARD_PIN_SPI_MOSI < 0
#error "A module of this setup uses SPI: the board profile must set CANDIDATE_PIN_SPI_SCK and CANDIDATE_PIN_SPI_MOSI"
#endif

#define HOST SPI3_HOST    /* VSPI; on its own pins (docs/hardware.md) the bus bypasses the GPIO matrix */
#define MAX_TRANSFER 8192 /* bytes per transaction; a display band of 320 x 8 RGB565 pixels is 5120 */

static const char *TAG = "bus_spi";

static _lock_t s_lock; /* zero is valid: the first _lock_acquire() sets the lock up */
static bool s_tried;
static esp_err_t s_result;

esp_err_t bus_spi_get(spi_host_device_t *host)
{
    _lock_acquire(&s_lock);
    if (!s_tried) {
        const spi_bus_config_t cfg = {
            .mosi_io_num = BOARD_PIN_SPI_MOSI,
            .miso_io_num = BOARD_PIN_SPI_MISO,
            .sclk_io_num = BOARD_PIN_SPI_SCK,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = MAX_TRANSFER,
            .flags = SPICOMMON_BUSFLAG_MASTER,
            .isr_cpu_id = ESP_INTR_CPU_AFFINITY_0, /* the CANopen tasks and the TWAI interrupt are on core 1 */
        };

        s_tried = true;
        s_result = spi_bus_initialize(HOST, &cfg, SPI_DMA_CH_AUTO);
        if (s_result == ESP_OK) {
#if BOARD_PIN_SPI_MISO >= 0
            /* MISO reads high while no device drives it: a panel that does not answer reads 0xFF */
            gpio_pullup_en(BOARD_PIN_SPI_MISO);
#endif
            ESP_LOGI(TAG, "SPI bus on SCK %d, MOSI %d, MISO %d", BOARD_PIN_SPI_SCK, BOARD_PIN_SPI_MOSI,
                     BOARD_PIN_SPI_MISO);
        } else {
            ESP_LOGE(TAG, "SPI bus on SCK %d, MOSI %d, MISO %d: %s", BOARD_PIN_SPI_SCK, BOARD_PIN_SPI_MOSI,
                     BOARD_PIN_SPI_MISO, esp_err_to_name(s_result));
        }
    }
    *host = HOST;
    esp_err_t result = s_result;
    _lock_release(&s_lock);
    return result;
}
