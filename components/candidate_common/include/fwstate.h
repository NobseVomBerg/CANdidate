#pragma once

/* State of the FW images and the boot selection, shared by BL and FW (docs/boot-update.md).
 * Two FW slots, ota_0 and ota_1. The FW slot (persist fw_slot) holds the FW the BL starts; the other slot takes the
 * next download, so the current FW stays until the new image is complete and checked. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_partition.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { FW_STATE_NONE = 0, FW_STATE_VALID = 1, FW_STATE_INVALID = 2 } fw_state_t;

const esp_partition_t *fwstate_slot_partition(uint8_t slot); /* ota_0 (slot 0) or ota_1 (slot 1) */
uint8_t fwstate_fw_slot(void);         /* the FW slot (persist fw_slot), 0 or 1 */
int fwstate_running_slot(void);        /* 0 or 1 for a FW running from ota_0 or ota_1, -1 otherwise (BL) */
bool fwstate_running_is_bl(void);      /* running partition is `factory` */
bool fwstate_fw_selected(void);        /* otadata selects the FW slot */
esp_err_t fwstate_verify_slot(uint8_t slot); /* esp_image_verify of that slot incl. SHA-256 */
esp_err_t fwstate_verify_fw(void);     /* the same for the FW slot */
void fwstate_pick_fw_slot(void);       /* BL: the FW slot holds no valid image but the other does: it becomes the FW slot */
esp_err_t fwstate_select_fw(void);     /* verify the FW slot; select the other slot first if it holds a valid image
                                          (rollback target), then the FW slot */
esp_err_t fwstate_select_bl(void);     /* erase otadata */
esp_err_t fwstate_invalidate_fw(void); /* erase the first sector of both slots */
const esp_partition_t *fwstate_download_partition(void); /* the slot that is not the FW slot */
uint32_t fwstate_fw_version(void);     /* coded version from the image header of the FW slot, 0 if invalid */
uint32_t fwstate_bl_version(void);     /* same for factory */
bool fwstate_fw_rolled_back(void);     /* image state of the FW slot is ESP_OTA_IMG_ABORTED (not confirmed, rolled back) */
bool fwstate_fw_pending(void);         /* image state of the running FW is ESP_OTA_IMG_PENDING_VERIFY */
esp_err_t fwstate_confirm_fw(void);    /* running image pending: mark it valid; otherwise no flash write */
/* FW: the running slot becomes the FW slot if it is not; *rolled_back_crc gets the stored CRC of the previous FW slot.
 * Returns true if the image in the previous FW slot was rolled back: state ESP_OTA_IMG_ABORTED (not confirmed), or
 * ESP_OTA_IMG_PENDING_VERIFY (selected, but the IDF bootloader could not load it). */
bool fwstate_claim_slot(uint32_t *rolled_back_crc);

#ifdef __cplusplus
}
#endif
