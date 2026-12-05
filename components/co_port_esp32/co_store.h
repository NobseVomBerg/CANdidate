#pragma once

#include "CANopen.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Store / restore of the OD block OD_PERSIST_COMM (0x1010 / 0x1011), key od_fw or od_bl in NVS namespace cfg.
 * co_store_load(): right after persist_init(), before anything writes OD values.
 * co_store_init(): after CO_new(), registers 0x1010 / 0x1011. */
void co_store_load(void);
void co_store_init(CO_t *co);

#ifdef __cplusplus
}
#endif
