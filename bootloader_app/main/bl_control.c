#include "bl_control.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_system.h"

#include "OD.h"
#include "bl_download.h"
#include "board.h"
#include "fwstate.h"
#include "persist.h"

#define ACTION_DELAY_MS 100 /* the SDO answer goes out first */
#define LED_HALF_PERIOD_MS 250 /* 2 Hz */
#define LED_DOWNLOAD_HALF_PERIOD_MS 50 /* 10 Hz while a download is in progress */
#define BL_EM_FW_REJECTED (CO_EM_MANUFACTURER_START + 16) /* critical manufacturer status bit: error register bit 7 */

static const char *TAG = "bl_control";

static volatile bool s_start_requested;
static volatile bool s_reset_requested;
static bool s_fw_valid;  /* the FW slot passed the image check at start, or a download into it ended well */
static bool s_rejected;  /* otadata selects the FW slot but the IDF bootloader started this app, or it was rolled back */
static uint32_t s_flash_status;
static OD_extension_t s_control_extension;

void bl_control_set_flash_status(uint32_t status)
{
    s_flash_status = status;
    OD_set_u32(OD_ENTRY_H1F57_flashStatusIdentification, 1, status, true);
}

void bl_control_fw_discarded(void)
{
    s_fw_valid = false;
    s_rejected = false;
    persist_set_fw_state(FW_STATE_NONE);
    persist_set_fw_crc(0, 0);
    persist_set_fw_crc(1, 0);
    OD_set_u32(OD_ENTRY_H1F56_programSoftwareIdentification, 1, 0, true);
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 3, 0, true);
}

void bl_control_fw_stored(uint8_t slot, uint32_t crc)
{
    persist_set_fw_crc(slot, crc);
    persist_set_fw_slot(slot); /* after the CRC: a power cut in between leaves the old FW slot */
    persist_set_fw_state(FW_STATE_VALID);
    s_fw_valid = true;
    s_rejected = false;
    OD_set_u32(OD_ENTRY_H1F56_programSoftwareIdentification, 1, crc, true);
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 3, fwstate_fw_version(), true);
    bl_control_set_flash_status(BL_FLASH_OK);
}

static ODR_t control_write(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    if (stream->subIndex != 1) {
        return OD_writeOriginal(stream, buf, count, count_written);
    }
    if (count != 1) {
        return ODR_TYPE_MISMATCH;
    }
    switch (*(const uint8_t *)buf) {
    case 0: /* stop: the bootloader is already running */
        break;
    case 1: /* start */
        if (!s_fw_valid || s_rejected) {
            return ODR_DATA_DEV_STATE;
        }
        s_start_requested = true;
        break;
    case 2: /* reset: restart, the boot selection stays */
        s_reset_requested = true;
        break;
    case 3: /* clear */
        bl_download_abort();
        if (fwstate_invalidate_fw() != ESP_OK || fwstate_select_bl() != ESP_OK) {
            return ODR_HW;
        }
        bl_control_fw_discarded();
        bl_control_set_flash_status(BL_FLASH_NO_VALID_PROGRAM);
        ESP_LOGI(TAG, "0x1F51 = 3: FW cleared");
        break;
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
        if (s_start_requested) {
            vTaskDelay(pdMS_TO_TICKS(ACTION_DELAY_MS));
            esp_err_t err = fwstate_select_fw();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "cannot select the FW: %s", esp_err_to_name(err));
                s_fw_valid = false;
                bl_control_set_flash_status(BL_FLASH_NO_VALID_PROGRAM);
                s_start_requested = false;
                continue;
            }
            ESP_LOGI(TAG, "0x1F51 = 1: restarting into the FW");
            esp_restart();
        }
    }
}

static void led_task(void *arg)
{
    bool on = false;

    for (;;) {
        on = !on;
        board_led_set(on);
        vTaskDelay(pdMS_TO_TICKS(bl_download_active() ? LED_DOWNLOAD_HALF_PERIOD_MS : LED_HALF_PERIOD_MS));
    }
}

void bl_control_init(void)
{
    bool selected = fwstate_fw_selected();
    bool rolled_back = fwstate_fw_rolled_back();
    s_rejected = selected || rolled_back;
    if (!s_rejected) {
        fwstate_pick_fw_slot();
    }
    s_fw_valid = fwstate_verify_fw() == ESP_OK;

    fw_state_t state;
    if (s_rejected) {
        state = FW_STATE_INVALID;
        s_flash_status = BL_FLASH_NO_VALID_PROGRAM;
        if (rolled_back) {
            ESP_LOGE(TAG, "the FW was not confirmed and the IDF bootloader rolled it back");
        } else {
            ESP_LOGE(TAG, "otadata selects ota_%u but the bootloader app runs: the FW was rejected",
                     (unsigned)fwstate_fw_slot());
        }
    } else if (s_fw_valid) {
        state = FW_STATE_VALID;
        s_flash_status = BL_FLASH_OK;
    } else {
        state = FW_STATE_NONE;
        s_flash_status = BL_FLASH_NO_VALID_PROGRAM;
    }
    if (persist_get_fw_state() != state) {
        persist_set_fw_state(state);
    }
    ESP_LOGI(TAG, "FW slot ota_%u, FW state %d, 0x1F57 = 0x%02lx", (unsigned)fwstate_fw_slot(), (int)state,
             (unsigned long)s_flash_status);

    bl_control_set_flash_status(s_flash_status);
    OD_set_u32(OD_ENTRY_H1F56_programSoftwareIdentification, 1, persist_get_fw_crc(fwstate_fw_slot()), true);
    /* 0x2000:03 is "0 if no valid FW"; a partial or damaged image still has a readable header */
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 3, s_fw_valid ? fwstate_fw_version() : 0, true);

    bl_download_init();

    s_control_extension.object = NULL;
    s_control_extension.read = OD_readOriginal;
    s_control_extension.write = control_write;
    OD_extension_init(OD_ENTRY_H1F51_programControl, &s_control_extension);

    xTaskCreate(action_task, "bl_action", 3072, NULL, 1, NULL);
    xTaskCreate(led_task, "bl_led", 2048, NULL, 1, NULL);
}

void bl_control_on_1ms(CO_t *co)
{
    bl_download_poll(co);
}

void bl_control_on_init(CO_t *co)
{
    if (s_rejected) {
        CO_errorReport(co->em, BL_EM_FW_REJECTED, CO_EMC_SOFTWARE_USER, s_flash_status);
    }
}
