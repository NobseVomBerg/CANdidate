#include "app_info.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

#include "co_app.h"
#include "OD.h"
#include "persist.h"
#include "version.h"

#define OD_STRING_SIZE 12 /* 11 characters and the terminator, as in the OD */
#define OD_STRING_LENGTH (OD_STRING_SIZE - 1) /* the OD reports the length without the terminator */

/* Version of the bootloader app in the factory partition, 0 if the running image is that partition or has no valid
 * app header. */
static uint32_t bootloader_version(void)
{
    const esp_partition_t *factory =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    esp_app_desc_t desc;

    if (factory == NULL || factory == esp_ota_get_running_partition()
        || esp_ota_get_partition_description(factory, &desc) != ESP_OK) {
        return 0;
    }
    return version_parse(desc.version);
}

static void set_string(const OD_entry_t *entry, const char *text)
{
    char *dst = OD_getPtr(entry, 0, OD_STRING_LENGTH, NULL);

    if (dst != NULL) {
        snprintf(dst, OD_STRING_SIZE, "%s", text);
    }
}

void app_info_init(void)
{
    char hw[OD_STRING_SIZE];
    uint16_t variant = persist_get_hw_variant();

    snprintf(hw, sizeof(hw), "%u", variant);
    set_string(OD_ENTRY_H1009_manufacturerHardwareVersion, hw);
    set_string(OD_ENTRY_H100A_manufacturerSoftwareVersion, version_running_str());

    OD_set_u16(OD_ENTRY_H2000_deviceInfo, 1, variant, true);
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 2, bootloader_version(), true);
    OD_set_u32(OD_ENTRY_H2000_deviceInfo, 3, version_running(), true);
    OD_set_u8(OD_ENTRY_H2000_deviceInfo, 4, 1, true); /* running app: FW */
}
