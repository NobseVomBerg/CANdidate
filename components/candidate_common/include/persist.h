#pragma once

/* The only NVS access in the project (architecture.md section 4). */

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

/* Update state (namespace upd): written by the BL. fw_state: 0 = none, 1 = valid, 2 = invalid (fwstate.h). */
uint32_t persist_get_fw_crc(void);
esp_err_t persist_set_fw_crc(uint32_t crc);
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
