#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "sdkconfig.h"

#include "CANopen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* After CO_CANopenInitPDO, before normal mode: OD extensions. May be NULL. */
    void (*on_init)(CO_t *co);
    /* From the 1 ms task, OD locked. May be NULL. */
    void (*on_1ms)(CO_t *co);
} co_app_config_t;

/* Reads node-ID and bitrate from persistence, starts the CANopen tasks. persist_init() comes first. */
esp_err_t co_app_start(const co_app_config_t *cfg);
CO_t *co_app_get(void);

/* True for the bitrates twai_new_node_onchip accepts on this chip (the LSS bit rate check uses it) */
bool co_port_bitrate_supported(uint16_t kbit);

#if CONFIG_CANDIDATE_CAN_SELF_TEST
/* Self-test hooks of the driver. The tap is called from the RX dispatch task for every received
 * frame (11-bit ID, bit 11 = RTR), before CANopenNode sees it. */
typedef void (*co_port_rx_tap_t)(uint16_t ident, uint8_t dlc, const uint8_t *data);
void co_port_set_rx_tap(co_port_rx_tap_t cb);
/* Own static frame, not one of CANopenNode's buffers. Blocks up to 100 ms for a free slot. */
esp_err_t co_port_send_raw(uint16_t id, const uint8_t *data, uint8_t dlc);

/* Bitrate of the running TWAI node in kbit/s, 0 if none */
uint16_t co_port_active_bitrate_kbit(void);

void co_selftest_start(void);
#endif

#ifdef __cplusplus
}
#endif
