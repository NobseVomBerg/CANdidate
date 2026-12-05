#pragma once

/* LED = bit 0 of 0x6200:01, written by SDO and RPDO; persisted 2 s after the last change, restored at start.
 * Call after persist_init() and board_led_init(), before co_app_start() (the OD extension must exist before
 * CO_CANopenInitPDO maps the object). */
void app_led_init(void);
