#pragma once

/* Pins and features of the board profile. No GPIO number lives anywhere else. */

#include <stdbool.h>

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_PIN_CAN_TX < 0 || CONFIG_CANDIDATE_PIN_CAN_RX < 0
#error "The board profile must set CANDIDATE_PIN_CAN_TX and CANDIDATE_PIN_CAN_RX"
#endif

#define BOARD_PIN_CAN_TX CONFIG_CANDIDATE_PIN_CAN_TX
#if CONFIG_CANDIDATE_CAN_SELF_TEST
#define BOARD_PIN_CAN_RX CONFIG_CANDIDATE_PIN_CAN_TX
#else
#define BOARD_PIN_CAN_RX CONFIG_CANDIDATE_PIN_CAN_RX
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* No-op if CONFIG_CANDIDATE_PIN_LED < 0 */
void board_led_init(void);
/* Applies CONFIG_CANDIDATE_LED_ACTIVE_LOW */
void board_led_set(bool on);
/* Logical state last set with board_led_set() */
bool board_led_get(void);

#ifdef __cplusplus
}
#endif
