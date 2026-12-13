#pragma once

/* The only NVS access in the project (architecture.md section 4). */

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PERSIST_DEFAULT_NODE_ID 0x10
#define PERSIST_DEFAULT_BITRATE_KBIT 500

/* nvs init (erase and retry if the partition is unusable), schema key */
esp_err_t persist_init(void);

/* Getters return the default if partition, namespace or key is missing. */
uint8_t persist_get_node_id(void);
esp_err_t persist_set_node_id(uint8_t id);
uint16_t persist_get_bitrate_kbit(void);
esp_err_t persist_set_bitrate_kbit(uint16_t kbit);
uint8_t persist_get_led_state(void);
esp_err_t persist_set_led_state(uint8_t state);

/* Blob in namespace cfg (the OD block of co_store). get: ESP_OK only if a blob of exactly len bytes exists. */
esp_err_t persist_set_block(const char *key, const void *data, size_t len);
esp_err_t persist_get_block(const char *key, void *data, size_t len);
/* Erases the whole namespace cfg (node-ID, bitrate, LED state, OD blocks). Not fctry, not upd. */
esp_err_t persist_erase_cfg(void);

/* Update state (namespace upd). fw_slot: the OTA slot (0 = ota_0, 1 = ota_1) of the FW the BL starts; the BL sets it
 * after a download, a running FW sets it to its own slot. The CRC-32 per slot is written by the BL. fw_state: 0 = none,
 * 1 = valid, 2 = invalid (fwstate.h), for the FW slot. */
uint8_t persist_get_fw_slot(void);
esp_err_t persist_set_fw_slot(uint8_t slot);
uint32_t persist_get_fw_crc(uint8_t slot);
esp_err_t persist_set_fw_crc(uint8_t slot, uint32_t crc);
uint8_t persist_get_fw_state(void);
esp_err_t persist_set_fw_state(uint8_t state);

/* Self-test progress (namespace selftest), so that it survives the change of app. Both are 0 if unset. */
void persist_get_selftest(uint32_t *stage, uint32_t *failed);
esp_err_t persist_set_selftest(uint32_t stage, uint32_t failed);

/* From the optional fctry partition (namespace fct) */
uint16_t persist_get_hw_variant(void);
/* Default: last 4 bytes of the base MAC, big endian */
uint32_t persist_get_serial(void);

#ifdef __cplusplus
}
#endif
