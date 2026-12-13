#pragma once

/* 0x1F51 (program control: write 0 = restart into the bootloader) and 0x1F56 (the CRC of the running slot), docs/object-dictionary.md.
 * Call after persist_init(), before co_app_start(). */
void app_update_init(void);
