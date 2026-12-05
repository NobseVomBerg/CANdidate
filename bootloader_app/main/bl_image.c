#include "bl_image.h"

#include <stdbool.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_rom_crc.h"

#define FW_PROJECT_NAME "candidate_fw"

_Static_assert(BL_IMAGE_HEAD_SIZE == sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t),
               "the header check needs exactly image header, segment header and app descriptor");

bool bl_image_check_header(const uint8_t *head)
{
    esp_image_header_t header;
    esp_app_desc_t desc;

    memcpy(&header, head, sizeof(header));
    memcpy(&desc, head + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof(desc));
    return header.magic == ESP_IMAGE_HEADER_MAGIC && header.chip_id == ESP_CHIP_ID_ESP32
           && desc.magic_word == ESP_APP_DESC_MAGIC_WORD
           && strncmp(desc.project_name, FW_PROJECT_NAME, sizeof(desc.project_name)) == 0;
}

const uint8_t *bl_image_transform(const uint8_t *data, size_t len, size_t *out_len)
{
    *out_len = len;
    return data;
}

uint32_t bl_image_crc32(uint32_t crc, const uint8_t *data, size_t len)
{
    return esp_rom_crc32_le(crc, data, len);
}
