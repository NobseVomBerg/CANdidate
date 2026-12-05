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

/* From the optional fctry partition (namespace fct) */
uint16_t persist_get_hw_variant(void);
/* Default: last 4 bytes of the base MAC, big endian */
uint32_t persist_get_serial(void);

#ifdef __cplusplus
}
#endif
