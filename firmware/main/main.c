#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

#include "app_fault.h"
#include "app_led.h"
#include "app_update.h"
#include "board.h"
#include "co_app.h"
#include "co_info.h"
#include "co_store.h"
#include "persist.h"
#include "version.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(persist_init());
    co_store_load();
    board_led_init();
    ESP_LOGI(TAG, "CANdidate firmware %s", version_running_str());

    co_info_init();
    app_led_init();
    app_update_init();
    app_fault_init();

    static const co_app_config_t cfg = {.on_init = app_fault_on_comm_reset, .on_1ms = app_fault_on_1ms};
    ESP_ERROR_CHECK(co_app_start(&cfg));
}
