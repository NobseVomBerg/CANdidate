#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "app_fault.h"
#include "app_led.h"
#include "app_update.h"
#include "board.h"
#include "co_app.h"
#include "co_info.h"
#include "co_store.h"
#include "fwstate.h"
#include "persist.h"
#include "version.h"

#define CONFIRM_TIMEOUT_MS 10000

static const char *TAG = "main";

#if CONFIG_CANDIDATE_CAN_SELF_TEST
bool selftest_skip_confirm(void); /* firmware/main/selftest_steps.c: step 41 needs an unconfirmed image */
#endif

/* The CANopen stack runs: the image proves itself, otherwise the IDF bootloader rolls it back at the next reset */
static void on_running(CO_t *co)
{
    (void)co;
#if CONFIG_CANDIDATE_CAN_SELF_TEST
    if (selftest_skip_confirm()) {
        ESP_LOGW(TAG, "self test: image not confirmed");
        return;
    }
#endif
    esp_err_t err = fwstate_confirm_fw();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot confirm the image: %s", esp_err_to_name(err));
    }
}

/* An image that is still unconfirmed after CONFIRM_TIMEOUT_MS restarts, and the IDF bootloader rolls it back. Without
 * it a FW whose CANopen start failed would stay alive, unreachable and never be replaced. */
static void confirm_timeout(void *arg)
{
    (void)arg;
    if (fwstate_fw_pending()) {
        ESP_LOGE(TAG, "image not confirmed after %d ms, restarting", CONFIRM_TIMEOUT_MS);
        esp_restart();
    }
}

void app_main(void)
{
    static const esp_timer_create_args_t confirm_args = {.callback = confirm_timeout, .name = "confirm"};
    esp_timer_handle_t confirm_timer;

    ESP_ERROR_CHECK(persist_init());
    co_store_load();
    board_led_init();
    ESP_LOGI(TAG, "CANdidate firmware %s", version_running_str());

    co_info_init();
    app_led_init();
    app_update_init();
    app_fault_init();

    static const co_app_config_t cfg = {
        .on_init = app_fault_on_comm_reset, .on_1ms = app_fault_on_1ms, .on_running = on_running};
    ESP_ERROR_CHECK(esp_timer_create(&confirm_args, &confirm_timer));
    ESP_ERROR_CHECK(esp_timer_start_once(confirm_timer, CONFIRM_TIMEOUT_MS * 1000ULL));
    ESP_ERROR_CHECK(co_app_start(&cfg));
}
