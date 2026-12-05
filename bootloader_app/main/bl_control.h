#pragma once

#include "co_app.h"

/* BL control (docs/milestones/M3-bootloader-app.md): FW state at start, 0x1F50, 0x1F51, 0x1F56, 0x1F57, 2 Hz LED.
 * Call after persist_init() and board_led_init(), before co_info_init() and co_app_start(). */
void bl_control_init(void);

/* co_app_config_t.on_init: reports a rejected FW as emergency after every communication reset. */
void bl_control_on_init(CO_t *co);