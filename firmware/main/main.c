#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

#include "board.h"
#include "co_app.h"
#include "persist.h"
#include "version.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(persist_init());
    board_led_init();
    ESP_LOGI(TAG, "CANdidate firmware %s", version_running_str());

    /* No application hooks in M1 */
    static const co_app_config_t cfg = {0};
    ESP_ERROR_CHECK(co_app_start(&cfg));

    /* LED on for 100 ms per second: shows the polarity (replaced in M2) */
    for (;;) {
        board_led_set(true);
        vTaskDelay(pdMS_TO_TICKS(100));
        board_led_set(false);
        vTaskDelay(pdMS_TO_TICKS(900));
    }
}
