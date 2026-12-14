/*
 * Hooks of the optional modules (docs/modules/README.md). A module adds one #if CONFIG_CANDIDATE_<MOD>_ENABLE block at
 * the top, which includes its header and checks OD_MOD_<MOD> of od_layout.h, so a build whose OD lacks the module's
 * objects, or has them without the module, stops; and one block to each hook it needs, its bit in modules_mask()
 * included. Without a module 0x2000:05 reads 0.
 */

#include "modules.h"

#include "sdkconfig.h"

#include "OD.h"
#include "od_layout.h"

#if CONFIG_CANDIDATE_DISPLAY_ENABLE
#ifndef OD_MOD_DISPLAY
#error "The OD of this build lacks the display objects: build the setup tft, or run tools/od_export.py firmware"
#endif
#include "mod_display.h"
#elif defined(OD_MOD_DISPLAY)
#error "The OD has the display objects but the module is off: delete the sdkconfig of this build folder"
#endif

/* NMT state changes, from CO_process() in the mainline task with the OD not locked: react quickly, never block */
static void on_nmt(CO_NMT_internalState_t state)
{
    (void)state;
}

uint32_t modules_mask(void)
{
    uint32_t mask = 0;
#if CONFIG_CANDIDATE_DISPLAY_ENABLE
    mask |= MODULE_BIT_DISPLAY;
#endif
    return mask;
}

void modules_init(void)
{
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 5, modules_mask(), true);
#if CONFIG_CANDIDATE_DISPLAY_ENABLE
    mod_display_init();
#endif
}

void modules_on_comm_reset(CO_t *co)
{
    CO_NMT_initCallbackChanged(co->NMT, on_nmt);
#if CONFIG_CANDIDATE_DISPLAY_ENABLE
    mod_display_on_comm_reset(co);
#endif
}

void modules_on_1ms(CO_t *co)
{
    (void)co;
}
