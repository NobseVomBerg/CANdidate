#include "bl_download.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

#include "OD.h"
#include "bl_control.h"
#include "bl_image.h"
#include "fwstate.h"

static const char *TAG = "bl_download";

static struct {
    bool active;   /* a stream is open (collecting the header, or writing) */
    bool ota_open; /* esp_ota_begin done, handle not yet ended or aborted */
    esp_ota_handle_t ota;
    uint8_t head[BL_IMAGE_HEAD_SIZE];
    size_t head_len;
    uint32_t crc;
    uint32_t total;
    uint8_t slot; /* the slot being written: the one that is not the FW slot */
} s_dl;

static OD_extension_t s_extension;

/* The stream is written from the mainline task (SDO server) and ended from the 1 ms task (poll): the two may run on
 * different cores. */
static SemaphoreHandle_t s_lock;

bool bl_download_active(void)
{
    return s_dl.active;
}

static void abort_locked(void)
{
    if (!s_dl.active) {
        return;
    }
    bool started = s_dl.ota_open;

    if (s_dl.ota_open) {
        esp_ota_abort(s_dl.ota);
        s_dl.ota_open = false;
    }
    s_dl.active = false;
    if (started) {
        bl_control_set_flash_status(BL_FLASH_NO_VALID_PROGRAM);
    }
    ESP_LOGW(TAG, "download ended before the last chunk, %lu bytes written", (unsigned long)s_dl.total);
}

void bl_download_abort(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    abort_locked();
    xSemaphoreGive(s_lock);
}

/* Called every millisecond with the OD locked: never wait here for a flash write of the mainline task. */
void bl_download_poll(CO_t *co)
{
    if (!s_dl.active || xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return;
    }
    if (co->SDOserver->state == CO_SDO_ST_IDLE) {
        abort_locked();
    }
    xSemaphoreGive(s_lock);
}

/* The stream ends with an SDO abort that carries odr; status goes to 0x1F57 */
static ODR_t fail(uint32_t status, ODR_t odr)
{
    if (s_dl.ota_open) {
        esp_ota_abort(s_dl.ota);
        s_dl.ota_open = false;
    }
    s_dl.active = false;
    bl_control_set_flash_status(status);
    return odr;
}

/* The image goes into the slot that is not the FW slot: the current FW stays valid and can still be started if the
 * download does not end well. */
static ODR_t begin_image(void)
{
    const esp_partition_t *fw = fwstate_download_partition();

    if (fw == NULL || esp_ota_begin(fw, OTA_WITH_SEQUENTIAL_WRITES, &s_dl.ota) != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed");
        return fail(BL_FLASH_WRITE_ERROR, ODR_HW);
    }
    s_dl.ota_open = true;
    s_dl.slot = fw->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1 ? 1 : 0;
    /* a reset during the download ends in the BL, which can still start the current FW */
    if (fwstate_select_bl() != ESP_OK) {
        ESP_LOGE(TAG, "cannot erase otadata");
        return fail(BL_FLASH_WRITE_ERROR, ODR_HW);
    }
    bl_control_set_flash_status(BL_FLASH_BUSY);
    ESP_LOGI(TAG, "download into ota_%u", (unsigned)s_dl.slot);
    return ODR_OK;
}

/* transform -> flash -> CRC (over the transferred bytes) */
static ODR_t write_image(const uint8_t *data, size_t len)
{
    size_t out_len;
    const uint8_t *out = bl_image_transform(data, len, &out_len);

    if (esp_ota_write(s_dl.ota, out, out_len) != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_write failed at byte %lu", (unsigned long)s_dl.total);
        return fail(BL_FLASH_WRITE_ERROR, ODR_HW);
    }
    s_dl.crc = bl_image_crc32(s_dl.crc, data, len);
    s_dl.total += len;
    return ODR_OK;
}

static ODR_t end_image(void)
{
    esp_ota_handle_t handle = s_dl.ota;

    s_dl.ota_open = false; /* esp_ota_end releases the handle also when the check fails */
    esp_err_t err = esp_ota_end(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "image check failed: %s", esp_err_to_name(err));
        return fail(BL_FLASH_FORMAT_ERROR, ODR_DATA_TRANSF);
    }
    s_dl.active = false;
    bl_control_fw_stored(s_dl.slot, s_dl.crc);
    ESP_LOGI(TAG, "image stored in ota_%u: %lu bytes, CRC-32 0x%08lx", (unsigned)s_dl.slot,
             (unsigned long)s_dl.total, (unsigned long)s_dl.crc);
    return ODR_OK;
}

/* Chunks arrive with ODR_PARTIAL expected until the last one: the SDO server sets stream->dataLength to the transfer
 * size when it hands over the last chunk (the OD entry has no length of its own). */
static ODR_t data_write_locked(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    if (stream->dataOffset == 0) {
        /* a new transfer: an old stream that nobody ended yet is dropped */
        abort_locked();
        memset(&s_dl, 0, sizeof(s_dl));
        s_dl.active = true;
    } else if (!s_dl.active) {
        return ODR_DATA_DEV_STATE;
    }

    const uint8_t *data = buf;
    size_t len = count;
    bool last = stream->dataLength != 0 && stream->dataOffset + count >= stream->dataLength;
    ODR_t odr;

    stream->dataOffset += count;
    *count_written = count;

    if (s_dl.head_len < BL_IMAGE_HEAD_SIZE) {
        size_t n = BL_IMAGE_HEAD_SIZE - s_dl.head_len;

        if (n > len) {
            n = len;
        }
        memcpy(s_dl.head + s_dl.head_len, data, n);
        s_dl.head_len += n;
        data += n;
        len -= n;
        if (s_dl.head_len < BL_IMAGE_HEAD_SIZE) {
            return last ? fail(BL_FLASH_FORMAT_ERROR, ODR_DATA_TRANSF) : ODR_PARTIAL;
        }
        if (!bl_image_check_header(s_dl.head)) {
            ESP_LOGE(TAG, "not a candidate_fw image for the ESP32");
            return fail(BL_FLASH_FORMAT_ERROR, ODR_DATA_TRANSF);
        }
        if ((odr = begin_image()) != ODR_OK || (odr = write_image(s_dl.head, BL_IMAGE_HEAD_SIZE)) != ODR_OK) {
            return odr;
        }
    }
    if (len > 0 && (odr = write_image(data, len)) != ODR_OK) {
        return odr;
    }
    return last ? end_image() : ODR_PARTIAL;
}

static ODR_t data_write(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    if (stream->subIndex != 1) {
        return OD_writeOriginal(stream, buf, count, count_written);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ODR_t odr = data_write_locked(stream, buf, count, count_written);
    xSemaphoreGive(s_lock);
    return odr;
}

void bl_download_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);
    s_extension.object = NULL;
    s_extension.read = OD_readOriginal;
    s_extension.write = data_write;
    OD_extension_init(OD_ENTRY_H1F50_programData, &s_extension);
}
