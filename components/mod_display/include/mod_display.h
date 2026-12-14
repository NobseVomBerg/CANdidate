#pragma once

/* Module display (docs/modules/display.md): a status page or four text lines on the panel of the Kconfig choice,
 * controlled by 0x2400. Called by firmware/main/modules.c only. */

#include "CANopen.h"

#ifdef __cplusplus
extern "C" {
#endif

/* modules_init(), before co_app_start(): the range check of 0x2400 and the display task */
void mod_display_init(void);
/* modules_on_comm_reset(), OD locked: hands over the stack and the node-ID and bitrate it has just started with */
void mod_display_on_comm_reset(CO_t *co);

#ifdef __cplusplus
}
#endif
