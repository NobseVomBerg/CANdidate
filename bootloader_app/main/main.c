#include "esp_log.h"

#include "bl_control.h"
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
    ESP_LOGI(TAG, "CANdidate bootloader app %s", version_running_str());

    co_info_init();
    bl_control_init();

    static const co_app_config_t cfg = {.on_init = bl_control_on_init, .on_1ms = bl_control_on_1ms};
    ESP_ERROR_CHECK(co_app_start(&cfg));
}
