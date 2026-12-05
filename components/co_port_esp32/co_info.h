#pragma once

/* Fills 0x1009, 0x100A and 0x2000 in BL and FW (docs/object-dictionary.md). Call before co_app_start(). */
void co_info_init(void);
