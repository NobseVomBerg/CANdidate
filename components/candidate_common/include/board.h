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

/* Shared SPI bus of the modules (components/bus_spi) and SPI display (components/mod_display), -1 = not wired */
#define BOARD_PIN_SPI_SCK CONFIG_CANDIDATE_PIN_SPI_SCK
#define BOARD_PIN_SPI_MOSI CONFIG_CANDIDATE_PIN_SPI_MOSI
#define BOARD_PIN_SPI_MISO CONFIG_CANDIDATE_PIN_SPI_MISO
#define BOARD_PIN_DISPLAY_CS CONFIG_CANDIDATE_PIN_DISPLAY_CS
#define BOARD_PIN_DISPLAY_DC CONFIG_CANDIDATE_PIN_DISPLAY_DC
#define BOARD_PIN_DISPLAY_RST CONFIG_CANDIDATE_PIN_DISPLAY_RST
#define BOARD_PIN_DISPLAY_BACKLIGHT CONFIG_CANDIDATE_PIN_DISPLAY_BACKLIGHT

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
