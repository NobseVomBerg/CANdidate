#include "fwstate.h"

#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

#include "persist.h"
#include "version.h"

static const char *TAG = "fwstate";

static uint8_t other(uint8_t slot)
{
    return slot == 0 ? 1 : 0;
}

const esp_partition_t *fwstate_slot_partition(uint8_t slot)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                    slot == 1 ? ESP_PARTITION_SUBTYPE_APP_OTA_1 : ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
}

static const esp_partition_t *bl_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
}

uint8_t fwstate_fw_slot(void)
{
    return persist_get_fw_slot();
}

static const esp_partition_t *fw_partition(void)
{
    return fwstate_slot_partition(fwstate_fw_slot());
}

int fwstate_running_slot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();

    if (running != NULL && running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
        return 0;
    }
    if (running != NULL && running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) {
        return 1;
    }
    return -1;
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
    const esp_partition_t *fw = fw_partition();
    return boot != NULL && fw != NULL && boot->address == fw->address;
}

esp_err_t fwstate_verify_slot(uint8_t slot)
{
    const esp_partition_t *part = fwstate_slot_partition(slot);
    if (part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const esp_partition_pos_t pos = {.offset = part->address, .size = part->size};
    esp_image_metadata_t meta;
    return esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta);
}

esp_err_t fwstate_verify_fw(void)
{
    return fwstate_verify_slot(fwstate_fw_slot());
}

void fwstate_pick_fw_slot(void)
{
    uint8_t slot = fwstate_fw_slot();

    if (fwstate_verify_slot(slot) != ESP_OK && fwstate_verify_slot(other(slot)) == ESP_OK) {
        ESP_LOGW(TAG, "ota_%u holds no valid image: ota_%u becomes the FW slot", (unsigned)slot, (unsigned)other(slot));
        persist_set_fw_slot(other(slot));
    }
}

esp_err_t fwstate_select_fw(void)
{
    uint8_t slot = fwstate_fw_slot();
    const esp_partition_t *fw = fwstate_slot_partition(slot);
    const esp_partition_t *prev = fwstate_slot_partition(other(slot));

    if (fw == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = fwstate_verify_slot(slot);
    if (err != ESP_OK) {
        return err; /* otadata stays as it is */
    }
    /* The other slot first, if it holds a valid image: its entry gets the lower sequence number, so the IDF bootloader
     * starts the FW slot and rolls back to the other one if that FW does not confirm itself. esp_ota_set_boot_partition
     * runs the image check of each. */
    if (prev != NULL && esp_ota_set_boot_partition(prev) == ESP_OK) {
        ESP_LOGI(TAG, "ota_%u is the rollback target", (unsigned)other(slot));
    }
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
    esp_err_t result = ESP_OK;

    for (uint8_t slot = 0; slot < 2; slot++) {
        const esp_partition_t *part = fwstate_slot_partition(slot);
        if (part == NULL) {
            result = ESP_ERR_NOT_FOUND;
            continue;
        }
        ESP_LOGW(TAG, "erasing the first sector of ota_%u", (unsigned)slot);
        esp_err_t err = esp_partition_erase_range(part, 0, 0x1000);
        if (err != ESP_OK) {
            result = err;
        }
    }
    return result;
}

const esp_partition_t *fwstate_download_partition(void)
{
    return fwstate_slot_partition(other(fwstate_fw_slot()));
}

uint32_t fwstate_fw_version(void)
{
    return header_version(fw_partition());
}

uint32_t fwstate_bl_version(void)
{
    return header_version(bl_partition());
}

static bool has_state(const esp_partition_t *part, esp_ota_img_states_t want)
{
    esp_ota_img_states_t state;

    return part != NULL && esp_ota_get_state_partition(part, &state) == ESP_OK && state == want;
}

bool fwstate_fw_rolled_back(void)
{
    return has_state(fw_partition(), ESP_OTA_IMG_ABORTED);
}

bool fwstate_fw_pending(void)
{
    return has_state(esp_ota_get_running_partition(), ESP_OTA_IMG_PENDING_VERIFY);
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

bool fwstate_claim_slot(uint32_t *rolled_back_crc)
{
    int running = fwstate_running_slot();
    uint8_t slot = fwstate_fw_slot();

    if (running < 0 || (uint8_t)running == slot) {
        return false;
    }
    /* ABORTED: that FW did not confirm itself. PENDING_VERIFY: the IDF bootloader selected it but could not load it
     * and started this FW instead (a broken ota_1 falls back to ota_0 without passing the BL). */
    const esp_partition_t *prev = fwstate_slot_partition(slot);
    bool rolled_back = has_state(prev, ESP_OTA_IMG_ABORTED) || has_state(prev, ESP_OTA_IMG_PENDING_VERIFY);
    if (rolled_back_crc != NULL) {
        *rolled_back_crc = persist_get_fw_crc(slot);
    }
    ESP_LOGW(TAG, "the FW slot was ota_%u, this FW runs from ota_%d and takes it over%s", (unsigned)slot, running,
             rolled_back ? " (the image there was rolled back)" : "");
    persist_set_fw_slot((uint8_t)running);
    return rolled_back;
}
