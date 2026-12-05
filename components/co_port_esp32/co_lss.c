/*
 * LSS slave callbacks (architecture.md section 8). The pending node-ID and bitrate live in co_app.c; CANopenNode
 * updates them and hands them to the store callback.
 */

#include "co_lss.h"

#include "esp_log.h"

#include "co_app.h"
#include "persist.h"

static const char *TAG = "co_lss";

static volatile bool s_switch_requested;
static volatile uint16_t s_switch_delay_ms;

static bool_t check_bitrate(void *object, uint16_t kbit)
{
    return co_port_bitrate_supported(kbit);
}

/* Runs inside CO_process(). The mainline task does the switch: it needs a communication reset, which re-registers
 * every CAN receive buffer. */
static void activate_bitrate(void *object, uint16_t delay_ms)
{
    s_switch_delay_ms = delay_ms;
    s_switch_requested = true;
}

static bool_t store_config(void *object, uint8_t node_id, uint16_t kbit)
{
    esp_err_t a = persist_set_node_id(node_id);
    esp_err_t b = persist_set_bitrate_kbit(kbit);

    if (a != ESP_OK || b != ESP_OK) {
        ESP_LOGE(TAG, "storing node-ID/bitrate failed");
        return false;
    }
    ESP_LOGI(TAG, "stored node-ID 0x%02x, %u kbit/s", node_id, kbit);
    return true;
}

void co_lss_init(CO_t *co)
{
    CO_LSSslave_initCkBitRateCall(co->LSSslave, NULL, check_bitrate);
    CO_LSSslave_initActBitRateCall(co->LSSslave, NULL, activate_bitrate);
    CO_LSSslave_initCfgStoreCall(co->LSSslave, NULL, store_config);
}

bool co_lss_take_bitrate_switch(uint16_t *delay_ms)
{
    if (!s_switch_requested) {
        return false;
    }
    *delay_ms = s_switch_delay_ms;
    s_switch_requested = false;
    return true;
}
