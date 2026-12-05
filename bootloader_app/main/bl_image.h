#pragma once

/* Image pipeline of the program download (docs/milestones/M4-program-download.md): header check, transform stage,
 * CRC-32. The transform stage is the place for a decryption in proprietary devices; here it is empty. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes needed for the header check: image header, first segment header, app descriptor */
#define BL_IMAGE_HEAD_SIZE 288

/* True if head[] (BL_IMAGE_HEAD_SIZE bytes) is an ESP32 app image whose descriptor names the project candidate_fw */
bool bl_image_check_header(const uint8_t *head);

/* Transform stage: returns the bytes to write (identity: the input itself) and their count in *out_len */
const uint8_t *bl_image_transform(const uint8_t *data, size_t len, size_t *out_len);

/* CRC-32 (IEEE 802.3, as zlib.crc32) over the transferred bytes; start with crc = 0 */
uint32_t bl_image_crc32(uint32_t crc, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
