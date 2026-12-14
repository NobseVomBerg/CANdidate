/*
 * Hooks of the optional modules (docs/modules/README.md). A module adds one #if CONFIG_CANDIDATE_<MOD>_ENABLE block to
 * each hook it needs and its bit to modules_mask(). That block also checks OD_MOD_<MOD> of od_layout.h, so a build whose
 * OD lacks the module's objects, or has them without the module, stops. Without a module 0x2000:05 reads 0.
 */

#include "modules.h"

#include "OD.h"

/* NMT state changes, from CO_process() in the mainline task with the OD not locked: react quickly, never block */
static void on_nmt(CO_NMT_internalState_t state)
{
    (void)state;
}

uint32_t modules_mask(void)
{
    uint32_t mask = 0;
    return mask;
}

void modules_init(void)
{
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 5, modules_mask(), true);
}

void modules_on_comm_reset(CO_t *co)
{
    CO_NMT_initCallbackChanged(co->NMT, on_nmt);
}

void modules_on_1ms(CO_t *co)
{
    (void)co;
}
