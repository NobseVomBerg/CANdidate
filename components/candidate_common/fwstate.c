#include "fwstate.h"

#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

#include "version.h"

static const char *TAG = "fwstate";

static const esp_partition_t *fw_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
}

static const esp_partition_t *bl_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
}

static uint32_t header_version(const esp_partition_t *part)
{
    esp_app_desc_t desc;

    if (part == NULL || esp_ota_get_partition_description(part, &desc) != ESP_OK) {
        return 0;
    }
    return version_parse(desc.version);
}

bool fwstate_running_is_bl(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    return running != NULL && running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY;
}

bool fwstate_fw_selected(void)
{
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    return boot != NULL && boot->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0;
}

esp_err_t fwstate_verify_fw(void)
{
    const esp_partition_t *fw = fw_partition();
    if (fw == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const esp_partition_pos_t pos = {.offset = fw->address, .size = fw->size};
    esp_image_metadata_t meta;
    return esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta);
}

esp_err_t fwstate_select_fw(void)
{
    const esp_partition_t *fw = fw_partition();
    if (fw == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    /* esp_ota_set_boot_partition runs the same image check first */
    return esp_ota_set_boot_partition(fw);
}

esp_err_t fwstate_select_bl(void)
{
    const esp_partition_t *otadata =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (otadata == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    return esp_partition_erase_range(otadata, 0, otadata->size);
}

esp_err_t fwstate_invalidate_fw(void)
{
    const esp_partition_t *fw = fw_partition();
    if (fw == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGW(TAG, "erasing the first sector of ota_0");
    return esp_partition_erase_range(fw, 0, 0x1000);
}

uint32_t fwstate_fw_version(void)
{
    return header_version(fw_partition());
}

uint32_t fwstate_bl_version(void)
{
    return header_version(bl_partition());
}

static bool fw_has_state(esp_ota_img_states_t want)
{
    esp_ota_img_states_t state;
    const esp_partition_t *fw = fw_partition();

    return fw != NULL && esp_ota_get_state_partition(fw, &state) == ESP_OK && state == want;
}

bool fwstate_fw_rolled_back(void)
{
    return fw_has_state(ESP_OTA_IMG_ABORTED);
}

bool fwstate_fw_pending(void)
{
    return fw_has_state(ESP_OTA_IMG_PENDING_VERIFY);
}

esp_err_t fwstate_confirm_fw(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;

    if (running == NULL || esp_ota_get_state_partition(running, &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        return ESP_OK;
    }
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "image confirmed (was pending verify)");
    }
    return err;
}
