#pragma once

/* Optional modules of the FW (docs/modules/README.md): the module mask 0x2000:05 and the hooks of co_app. */

#include <stdint.h>

#include "CANopen.h"

/* Bits of the module mask, one per module, as #define MODULE_BIT_<MOD> (1UL << n): n is the bit of the module table
 * in docs/modules/README.md (tests/test_repo.py compares them). A module's line comes with the module. */
#define MODULE_BIT_DISPLAY (1UL << 2)

/* Bits of the modules this build contains (0x2000:05) */
uint32_t modules_mask(void);

/* After persist_init(), before co_app_start(): fills 0x2000:05, then each module's init (OD extensions, its task) */
void modules_init(void);
/* co_app on_init: after every communication reset, OD locked. Registers the NMT hook again (CO_NMT_init clears it). */
void modules_on_comm_reset(CO_t *co);
/* co_app on_1ms: from the 1 ms task, OD locked, never blocks */
void modules_on_1ms(CO_t *co);
