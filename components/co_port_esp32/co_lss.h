#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "CANopen.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Registers the bit rate check, bit timing activation and store callbacks at the LSS slave. Call after CO_LSSinit(). */
void co_lss_init(CO_t *co);

/* True once after the LSS master activated a new bit timing. *delay_ms is the switch delay of the request. The
 * pending bitrate was already set by "configure bit timing". Called from the mainline task. */
bool co_lss_take_bitrate_switch(uint16_t *delay_ms);

#ifdef __cplusplus
}
#endif
