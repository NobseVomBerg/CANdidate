#include "co_info.h"

#include <stdio.h>

#include "esp_log.h"

#include "co_app.h"
#include "OD.h"
#include "fwstate.h"
#include "persist.h"
#include "version.h"

#define OD_STRING_SIZE 12 /* 11 characters and the terminator, as in the OD */
#define OD_STRING_LENGTH (OD_STRING_SIZE - 1) /* the OD reports the length without the terminator */

static void set_string(const OD_entry_t *entry, const char *text)
{
    char *dst = OD_getPtr(entry, 0, OD_STRING_LENGTH, NULL);

    if (dst != NULL) {
        snprintf(dst, OD_STRING_SIZE, "%s", text);
    }
}

void co_info_init(void)
{
    char hw[OD_STRING_SIZE];
    uint16_t variant = persist_get_hw_variant();
    bool bl = fwstate_running_is_bl();

    snprintf(hw, sizeof(hw), "%u", variant);
    set_string(OD_ENTRY_H1009_manufacturerHardwareVersion, hw);
    set_string(OD_ENTRY_H100A_manufacturerSoftwareVersion, version_running_str());

    OD_set_u16(OD_ENTRY_H2000_deviceInfo, 1, variant, true);
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 2, bl ? version_running() : fwstate_bl_version(), true);
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 3, bl ? fwstate_fw_version() : version_running(), true);
    OD_set_u8(OD_ENTRY_H2000_deviceInfo, 4, bl ? 2 : 1, true);
    ESP_LOGI("co_info", "hardware variant %u, serial 0x%08lx", variant, (unsigned long)persist_get_serial());
}
