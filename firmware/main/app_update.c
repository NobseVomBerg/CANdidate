#include "app_update.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_system.h"

#include "co_app.h"
#include "OD.h"
#include "fwstate.h"
#include "persist.h"

#define ACTION_DELAY_MS 100 /* the SDO answer goes out first */
#define ACTION_TASK_PRIO 1
#define ACTION_TASK_STACK 3072

static const char *TAG = "app_update";

static volatile bool s_stop_requested;
static volatile bool s_reset_requested;
static OD_extension_t s_control_extension;

static ODR_t control_write(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    if (stream->subIndex != 1) {
        return OD_writeOriginal(stream, buf, count, count_written);
    }
    if (count != 1) {
        return ODR_TYPE_MISMATCH;
    }
    switch (*(const uint8_t *)buf) {
    case 0: /* stop: back to the bootloader */
        s_stop_requested = true;
        break;
    case 1: /* start: already running */
        break;
    case 2: /* reset: restart, the boot selection stays */
        s_reset_requested = true;
        break;
    case 3: /* clear: only the bootloader can do it */
        return ODR_DATA_DEV_STATE;
    default:
        return ODR_INVALID_VALUE;
    }
    *count_written = 1;
    return ODR_OK;
}

static void action_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (s_reset_requested) {
            vTaskDelay(pdMS_TO_TICKS(ACTION_DELAY_MS));
            ESP_LOGI(TAG, "0x1F51 = 2: restarting");
            esp_restart();
        }
        if (s_stop_requested) {
            vTaskDelay(pdMS_TO_TICKS(ACTION_DELAY_MS));
            esp_err_t err = fwstate_select_bl();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "cannot erase otadata: %s", esp_err_to_name(err));
                s_stop_requested = false;
                continue;
            }
            ESP_LOGI(TAG, "0x1F51 = 0: restarting into the bootloader");
            esp_restart();
        }
    }
}

void app_update_init(void)
{
    /* the CRC of this FW's own slot, also after a rollback */
    int slot = fwstate_running_slot();
    OD_set_u32(OD_ENTRY_H1F56_programSoftwareIdentification, 1, slot < 0 ? 0 : persist_get_fw_crc((uint8_t)slot),
               true);

    s_control_extension.object = NULL;
    s_control_extension.read = OD_readOriginal;
    s_control_extension.write = control_write;
    OD_extension_init(OD_ENTRY_H1F51_programControl, &s_control_extension);

    xTaskCreate(action_task, "fw_update", ACTION_TASK_STACK, NULL, ACTION_TASK_PRIO, NULL);
}
