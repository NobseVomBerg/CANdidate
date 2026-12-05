#include "esp_log.h"

#include "bl_control.h"
#include "board.h"
#include "co_app.h"
#include "co_info.h"
#include "persist.h"
#include "version.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(persist_init());
    board_led_init();
    ESP_LOGI(TAG, "CANdidate bootloader app %s", version_running_str());

    bl_control_init();
    co_info_init();

    static const co_app_config_t cfg = {.on_init = bl_control_on_init};
    ESP_ERROR_CHECK(co_app_start(&cfg));
}