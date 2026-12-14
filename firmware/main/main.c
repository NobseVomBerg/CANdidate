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
#include "modules.h"
#include "persist.h"
#include "version.h"

#define CONFIRM_TIMEOUT_MS 10000
#define EM_BIT_ROLLED_BACK 0x41 /* manufacturer range of the error status bits; app_fault.c uses 0x40 */

static const char *TAG = "main";

#if CONFIG_CANDIDATE_CAN_SELF_TEST
bool selftest_skip_confirm(void); /* firmware/main/selftest_steps.c: step 41 needs an unconfirmed image */
#endif

/* The CANopen stack runs: the image proves itself, otherwise the IDF bootloader rolls it back at the next reset.
 * A FW that runs from the other slot than the FW slot takes it over; if the image there was rolled back, it says so
 * once (EMCY 0x6200, cleared at once, info = the CRC of that image). */
static void on_running(CO_t *co)
{
    uint32_t rolled_back_crc = 0;
    if (fwstate_claim_slot(&rolled_back_crc)) {
        ESP_LOGW(TAG, "the new FW (CRC-32 0x%08lx) was rolled back: this FW runs again",
                 (unsigned long)rolled_back_crc);
        CO_errorReport(co->em, EM_BIT_ROLLED_BACK, CO_EMC_SOFTWARE_USER, rolled_back_crc);
        CO_errorReset(co->em, EM_BIT_ROLLED_BACK, rolled_back_crc);
    }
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

/* co_app hooks: fault injection and the modules */
static void on_comm_reset(CO_t *co)
{
    app_fault_on_comm_reset(co);
    modules_on_comm_reset(co);
}

static void on_1ms(CO_t *co)
{
    app_fault_on_1ms(co);
    modules_on_1ms(co);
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
    modules_init();

    static const co_app_config_t cfg = {.on_init = on_comm_reset, .on_1ms = on_1ms, .on_running = on_running};
    ESP_ERROR_CHECK(esp_timer_create(&confirm_args, &confirm_timer));
    ESP_ERROR_CHECK(esp_timer_start_once(confirm_timer, CONFIRM_TIMEOUT_MS * 1000ULL));
    ESP_ERROR_CHECK(co_app_start(&cfg));
}
