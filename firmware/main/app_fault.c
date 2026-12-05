#include "app_fault.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "OD.h"
#include "co_app.h"

#define EM_BIT_INJECTED 0x40 /* manufacturer range of the error status bits */
#define MAX_SDO_DELAY_MS 10000
#define BUS_OFF_DELAY_MS 100 /* the SDO answer goes out first */
#define TASK_PRIO 1
#define TASK_STACK 2048

static const char *TAG = "app_fault";

static uint16_t s_code; /* active injected EMCY code, 0 = none */
static int64_t s_pause_end_us; /* 0 = no heartbeat pause */
static uint16_t s_delay_ms;
static volatile bool s_bus_off_requested;
static OD_extension_t s_extension;

static void end_pause(CO_t *co)
{
    uint16_t period_ms = 0;

    OD_get_u16(OD_ENTRY_H1017_producerHeartbeatTime, 0, &period_ms, true);
    co->NMT->HBproducerTime_us = (uint32_t)period_ms * 1000U;
    co->NMT->HBproducerTimer = 0; /* heartbeat at once */
    s_pause_end_us = 0;
}

static void reset_injected_error(CO_t *co)
{
    if (s_code != 0) {
        CO_errorReset(co->em, EM_BIT_INJECTED, 0);
        s_code = 0;
    }
}

static ODR_t fault_read(OD_stream_t *stream, void *buf, OD_size_t count, OD_size_t *count_read)
{
    if (stream == NULL || buf == NULL || count_read == NULL) {
        return ODR_DEV_INCOMPAT;
    }
    uint16_t value;

    switch (stream->subIndex) {
    case 1:
        value = s_code;
        break;
    case 2:
        if (s_pause_end_us == 0) {
            value = 0;
        } else {
            int64_t left_ms = (s_pause_end_us - esp_timer_get_time()) / 1000;
            value = left_ms > 0 ? (uint16_t)left_ms : 0;
        }
        break;
    case 3:
        value = s_delay_ms;
        break;
    case 4:
        value = 0;
        break;
    default:
        return OD_readOriginal(stream, buf, count, count_read);
    }
    OD_size_t size = stream->subIndex == 4 ? 1 : 2;
    if (count < size) {
        return ODR_DEV_INCOMPAT;
    }
    ((uint8_t *)buf)[0] = (uint8_t)value;
    if (size == 2) {
        ((uint8_t *)buf)[1] = (uint8_t)(value >> 8);
    }
    *count_read = size;
    return ODR_OK;
}

static ODR_t fault_write(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    if (stream == NULL || buf == NULL || count_written == NULL) {
        return ODR_DEV_INCOMPAT;
    }
    CO_t *co = co_app_get();

    if (stream->subIndex < 1 || stream->subIndex > 4) {
        return OD_writeOriginal(stream, buf, count, count_written);
    }
    if (count != (stream->subIndex == 4 ? 1U : 2U)) {
        return ODR_TYPE_MISMATCH;
    }
    const uint8_t *b = buf;
    uint16_t value = stream->subIndex == 4 ? b[0] : (uint16_t)(b[0] | (b[1] << 8));

    switch (stream->subIndex) {
    case 1:
        reset_injected_error(co);
        if (value != 0) {
            CO_errorReport(co->em, EM_BIT_INJECTED, value, 0);
            s_code = value;
        }
        break;
    case 2:
        if (value == 0) {
            end_pause(co);
        } else {
            co->NMT->HBproducerTime_us = 0;
            s_pause_end_us = esp_timer_get_time() + (int64_t)value * 1000;
        }
        break;
    case 3:
        if (value > MAX_SDO_DELAY_MS) {
            return ODR_VALUE_HIGH;
        }
        s_delay_ms = value;
        co_port_set_rx_delay(0x600 + co->NMT->nodeId, value);
        break;
    case 4:
        if (value != 1) {
            return ODR_INVALID_VALUE;
        }
        s_bus_off_requested = true;
        break;
    }
    *count_written = count;
    return ODR_OK;
}

static void fault_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (s_bus_off_requested) {
            vTaskDelay(pdMS_TO_TICKS(BUS_OFF_DELAY_MS));
            s_bus_off_requested = false;
            ESP_LOGI(TAG, "0x2100:04: bus-off");
            co_port_force_bus_off();
        }
    }
}

void app_fault_on_1ms(CO_t *co)
{
    if (s_pause_end_us != 0 && esp_timer_get_time() >= s_pause_end_us) {
        end_pause(co);
    }
}

void app_fault_on_comm_reset(CO_t *co)
{
    s_pause_end_us = 0;
    s_delay_ms = 0;
    s_bus_off_requested = false;
    co_port_set_rx_delay(0, 0);
    reset_injected_error(co);
}

void app_fault_init(void)
{
    s_extension.object = NULL;
    s_extension.read = fault_read;
    s_extension.write = fault_write;
    OD_extension_init(OD_ENTRY_H2100_faultInjection, &s_extension);

    xTaskCreate(fault_task, "fault", TASK_STACK, NULL, TASK_PRIO, NULL);
}
