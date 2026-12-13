#include "persist.h"

#include <stdbool.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define SCHEMA_VERSION 1
#define FCTRY_PARTITION "fctry"

static const char *TAG = "persist";

static bool s_nvs_ok;
static bool s_fctry_ok;

static esp_err_t cfg_open(nvs_open_mode_t mode, nvs_handle_t *h)
{
    if (!s_nvs_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    return nvs_open("cfg", mode, h);
}

static esp_err_t cfg_set_u8(const char *key, uint8_t value)
{
    nvs_handle_t h;
    esp_err_t err = cfg_open(NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t cfg_set_u16(const char *key, uint16_t value)
{
    nvs_handle_t h;
    esp_err_t err = cfg_open(NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u16(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static uint8_t cfg_get_u8(const char *key, uint8_t def)
{
    nvs_handle_t h;
    uint8_t value;

    if (cfg_open(NVS_READONLY, &h) != ESP_OK) {
        return def;
    }
    if (nvs_get_u8(h, key, &value) != ESP_OK) {
        value = def;
    }
    nvs_close(h);
    return value;
}

esp_err_t persist_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "nvs partition unusable (%s), erasing", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_nvs_ok = true;

    /* A missing fctry partition is normal: the defaults apply. */
    s_fctry_ok = nvs_flash_init_partition(FCTRY_PARTITION) == ESP_OK;

    nvs_handle_t h;
    err = cfg_open(NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t schema = 0;
    if (nvs_get_u8(h, "schema", &schema) != ESP_OK) {
        /* First start. Later schema changes get their migration step here. */
        err = nvs_set_u8(h, "schema", SCHEMA_VERSION);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
    }
    nvs_close(h);
    return err;
}

uint8_t persist_get_node_id(void)
{
    return cfg_get_u8("node_id", PERSIST_DEFAULT_NODE_ID);
}

esp_err_t persist_set_node_id(uint8_t id)
{
    return cfg_set_u8("node_id", id);
}

uint16_t persist_get_bitrate_kbit(void)
{
    nvs_handle_t h;
    uint16_t value;

    if (cfg_open(NVS_READONLY, &h) != ESP_OK) {
        return PERSIST_DEFAULT_BITRATE_KBIT;
    }
    if (nvs_get_u16(h, "bitrate", &value) != ESP_OK) {
        value = PERSIST_DEFAULT_BITRATE_KBIT;
    }
    nvs_close(h);
    return value;
}

esp_err_t persist_set_bitrate_kbit(uint16_t kbit)
{
    return cfg_set_u16("bitrate", kbit);
}

uint8_t persist_get_led_state(void)
{
    return cfg_get_u8("led_state", 0);
}

esp_err_t persist_set_led_state(uint8_t state)
{
    return cfg_set_u8("led_state", state);
}

esp_err_t persist_set_block(const char *key, const void *data, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = cfg_open(NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t persist_get_block(const char *key, void *data, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = cfg_open(NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err;
    }
    size_t stored = 0;
    err = nvs_get_blob(h, key, NULL, &stored);
    if (err == ESP_OK && stored != len) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, data, &stored);
    }
    nvs_close(h);
    return err;
}

esp_err_t persist_erase_cfg(void)
{
    nvs_handle_t h;
    esp_err_t err = cfg_open(NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_erase_all(h);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t ns_set_u32(const char *ns, const char *key, uint32_t value)
{
    nvs_handle_t h;

    if (!s_nvs_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_open(ns, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u32(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static uint32_t ns_get_u32(const char *ns, const char *key, uint32_t def)
{
    nvs_handle_t h;
    uint32_t value = def;

    if (s_nvs_ok && nvs_open(ns, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u32(h, key, &value) != ESP_OK) {
            value = def;
        }
        nvs_close(h);
    }
    return value;
}

/* Slot 0 keeps the key of the one-slot layout, so a node updated from it keeps the CRC of its FW */
static const char *fw_crc_key(uint8_t slot)
{
    return slot == 1 ? "fw_crc1" : "fw_crc";
}

uint32_t persist_get_fw_crc(uint8_t slot)
{
    return ns_get_u32("upd", fw_crc_key(slot), 0);
}

esp_err_t persist_set_fw_crc(uint8_t slot, uint32_t crc)
{
    return ns_set_u32("upd", fw_crc_key(slot), crc);
}

uint8_t persist_get_fw_slot(void)
{
    return ns_get_u32("upd", "fw_slot", 0) == 1 ? 1 : 0;
}

esp_err_t persist_set_fw_slot(uint8_t slot)
{
    return ns_set_u32("upd", "fw_slot", slot == 1 ? 1 : 0);
}

uint8_t persist_get_fw_state(void)
{
    nvs_handle_t h;
    uint8_t value = 0;

    if (s_nvs_ok && nvs_open("upd", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "fw_state", &value) != ESP_OK) {
            value = 0;
        }
        nvs_close(h);
    }
    return value;
}

esp_err_t persist_set_fw_state(uint8_t state)
{
    nvs_handle_t h;

    if (!s_nvs_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_open("upd", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, "fw_state", state);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

void persist_get_selftest(uint32_t *stage, uint32_t *failed)
{
    *stage = ns_get_u32("selftest", "stage", 0);
    *failed = ns_get_u32("selftest", "failed", 0);
}

esp_err_t persist_set_selftest(uint32_t stage, uint32_t failed)
{
    esp_err_t err = ns_set_u32("selftest", "stage", stage);
    return err != ESP_OK ? err : ns_set_u32("selftest", "failed", failed);
}

uint16_t persist_get_hw_variant(void)
{
    uint16_t value = CONFIG_CANDIDATE_HW_VARIANT;
    nvs_handle_t h;

    if (s_fctry_ok && nvs_open_from_partition(FCTRY_PARTITION, "fct", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u16(h, "hw_variant", &value) != ESP_OK) {
            value = CONFIG_CANDIDATE_HW_VARIANT;
        }
        nvs_close(h);
    }
    return value;
}

uint32_t persist_get_serial(void)
{
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    const uint32_t def = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) | ((uint32_t)mac[4] << 8) | mac[5];
    uint32_t value = def;
    nvs_handle_t h;

    if (s_fctry_ok && nvs_open_from_partition(FCTRY_PARTITION, "fct", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u32(h, "serial", &value) != ESP_OK) {
            value = def;
        }
        nvs_close(h);
    }
    return value;
}
