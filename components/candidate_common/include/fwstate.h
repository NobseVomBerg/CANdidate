#pragma once

/* State of the FW image and the boot selection, shared by BL and FW (docs/architecture.md sections 2 and 6). */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { FW_STATE_NONE = 0, FW_STATE_VALID = 1, FW_STATE_INVALID = 2 } fw_state_t;

bool fwstate_running_is_bl(void); /* running partition is `factory` */
bool fwstate_fw_selected(void);   /* otadata selects ota_0 */
esp_err_t fwstate_verify_fw(void); /* esp_image_verify of ota_0 incl. SHA-256 */
esp_err_t fwstate_select_fw(void); /* verify, then esp_ota_set_boot_partition(ota_0) */
esp_err_t fwstate_select_bl(void); /* erase otadata */
esp_err_t fwstate_invalidate_fw(void); /* erase the first sector of ota_0 */
uint32_t fwstate_fw_version(void); /* coded version from the ota_0 image header, 0 if invalid */
uint32_t fwstate_bl_version(void); /* same for factory */
bool fwstate_fw_rolled_back(void); /* image state of ota_0 is ESP_OTA_IMG_ABORTED (not confirmed, rolled back) */
bool fwstate_fw_pending(void);     /* image state of ota_0 is ESP_OTA_IMG_PENDING_VERIFY */
esp_err_t fwstate_confirm_fw(void); /* running image pending: mark it valid; otherwise no flash write */

#ifdef __cplusplus
}
#endif
