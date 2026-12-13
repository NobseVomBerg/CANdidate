#pragma once

#include "co_app.h"

/* 0x1F57 values (docs/object-dictionary.md): error code << 1 | busy bit */
#define BL_FLASH_OK 0x00
#define BL_FLASH_BUSY 0x01
#define BL_FLASH_NO_VALID_PROGRAM 0x02
#define BL_FLASH_FORMAT_ERROR 0x06 /* data format error or CRC error */
#define BL_FLASH_WRITE_ERROR 0x0A

/* BL control (docs/milestones/M3-bootloader-app.md): FW state at start, 0x1F51, 0x1F56, 0x1F57, LED (2 Hz, 10 Hz
 * during a download). Call after persist_init(), board_led_init() and co_info_init(), before co_app_start(). */
void bl_control_init(void);

/* co_app_config_t.on_init: reports a rejected FW as emergency after every communication reset. */
void bl_control_on_init(CO_t *co);

/* co_app_config_t.on_1ms: ends a download stream that the client abandoned. */
void bl_control_on_1ms(CO_t *co);

/* For bl_download: 0x1F57 */
void bl_control_set_flash_status(uint32_t status);
/* 0x1F51 = 3 cleared both slots: no valid FW any more (fw_state none, both CRCs 0, 0x1F56 = 0, 0x2000:03 = 0) */
void bl_control_fw_discarded(void);
/* A download into slot has ended with a valid image: it becomes the FW slot; fw_state valid, CRC stored,
 * 0x1F56 = crc, 0x2000:03, 0x1F57 = 0 */
void bl_control_fw_stored(uint8_t slot, uint32_t crc);
