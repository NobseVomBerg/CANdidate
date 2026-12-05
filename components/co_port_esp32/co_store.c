#include "co_store.h"

#include <string.h>

#include "esp_log.h"

#include "OD.h"
#include "storage/CO_storage.h"
#include "fwstate.h"
#include "od_layout.h"
#include "persist.h"

static const char *TAG = "co_store";

typedef struct {
    uint32_t layout;
    uint32_t len;
} block_header_t;

/* header followed by the bytes of OD_PERSIST_COMM */
static struct {
    block_header_t header;
    uint8_t data[sizeof(OD_PERSIST_COMM)];
} s_block;

static CO_storage_t s_storage;
static CO_storage_entry_t s_entries[1];

static const char *block_key(void)
{
    return fwstate_running_is_bl() ? "od_bl" : "od_fw";
}

void co_store_load(void)
{
    esp_err_t err = persist_get_block(block_key(), &s_block, sizeof(s_block));

    if (err != ESP_OK) {
        ESP_LOGI(TAG, "no stored parameters (%s)", block_key());
    } else if (s_block.header.layout != OD_PERSIST_COMM_LAYOUT || s_block.header.len != sizeof(OD_PERSIST_COMM)) {
        ESP_LOGI(TAG, "stored parameters ignored: other layout 0x%08lx, %lu bytes", (unsigned long)s_block.header.layout,
                 (unsigned long)s_block.header.len);
    } else {
        memcpy(&OD_PERSIST_COMM, s_block.data, sizeof(OD_PERSIST_COMM));
        ESP_LOGI(TAG, "stored parameters loaded (%s, %lu bytes)", block_key(), (unsigned long)s_block.header.len);
    }
}

static ODR_t store_cb(CO_storage_entry_t *entry, CO_CANmodule_t *CANmodule)
{
    CO_LOCK_OD(CANmodule);
    s_block.header.layout = OD_PERSIST_COMM_LAYOUT;
    s_block.header.len = sizeof(OD_PERSIST_COMM);
    memcpy(s_block.data, entry->addr, entry->len);
    CO_UNLOCK_OD(CANmodule);

    esp_err_t err = persist_set_block(block_key(), &s_block, sizeof(s_block));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving parameters failed: %s", esp_err_to_name(err));
        return ODR_HW;
    }
    ESP_LOGI(TAG, "parameters saved (%s)", block_key());
    return ODR_OK;
}

static ODR_t restore_cb(CO_storage_entry_t *entry, CO_CANmodule_t *CANmodule)
{
    (void)entry;
    (void)CANmodule;
    esp_err_t err = persist_erase_cfg();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "erasing cfg failed: %s", esp_err_to_name(err));
        return ODR_HW;
    }
    ESP_LOGI(TAG, "namespace cfg erased, defaults apply after the next reset");
    return ODR_OK;
}

void co_store_init(CO_t *co)
{
    s_entries[0] = (CO_storage_entry_t){
        .addr = &OD_PERSIST_COMM,
        .len = sizeof(OD_PERSIST_COMM),
        .subIndexOD = 2,
        .attr = CO_storage_cmd | CO_storage_restore,
    };
    if (CO_storage_init(&s_storage, co->CANmodule, OD_ENTRY_H1010_storeParameters,
                        OD_ENTRY_H1011_restoreDefaultParameters, store_cb, restore_cb, s_entries, 1) != CO_ERROR_NO) {
        ESP_LOGE(TAG, "CO_storage_init failed");
        return;
    }
    s_storage.enabled = true;
}
