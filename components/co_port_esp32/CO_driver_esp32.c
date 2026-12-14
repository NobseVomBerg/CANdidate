/*
 * CANopenNode CO_driver on esp_twai (ESP32 on-chip TWAI).
 * Design: docs/milestones/M1-port-design.md. Structure follows CANopenNode example/CO_driver_blank.c.
 */

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "soc/gpio_sig_map.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"

#include "301/CO_driver.h"
#include "board.h"
#include "co_app.h"

#define RX_QUEUE_LEN 32
#define DISPATCH_TASK_PRIO 7
#define DISPATCH_TASK_STACK 3072
#define RAW_SLOTS 16
#define FORCED_BUS_OFF_TIMEOUT_US 2000000

static const char *TAG = "co_port";

typedef struct {
    uint16_t ident; /* bit 11 = RTR */
    uint8_t dlc;
    uint8_t bus_off; /* 1: not a frame, the node went bus-off */
    uint8_t data[8];
} rx_item_t;

static twai_node_handle_t s_node;
static CO_CANmodule_t *s_module;
static bool s_running; /* node enabled */
static volatile uint16_t s_active_kbit; /* bitrate of the current node, 0 if none */
static QueueHandle_t s_rx_queue;
static SemaphoreHandle_t s_send_mutex;
static SemaphoreHandle_t s_rx_mutex; /* dispatch vs. re-initialisation */
static SemaphoreHandle_t s_od_mutex; /* recursive */
static portMUX_TYPE s_emcy_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_rx_overflow;
static volatile uint16_t s_rx_delay_ident; /* fault injection: frames with this identifier wait before the stack sees them */
static volatile uint16_t s_rx_delay_ms;
static volatile bool s_rx_forced_recessive; /* fault injection: the TWAI RX signal is tied to recessive */
static volatile int64_t s_rx_forced_until_us; /* reconnect then if no frame was sent, so no bus-off came */
/* A bus-off happened. The EMCY for it can only leave after the recovery, so CO_CANmodule_process() reports the bus-off
 * once the node is active again (s_bus_off_reported: reported to the stack, cleared with the next poll). */
static volatile bool s_bus_off_pending;
static bool s_bus_off_reported;

#if CONFIG_CANDIDATE_CAN_SELF_TEST
static co_port_rx_tap_t s_tap;
static twai_frame_t s_raw_frames[RAW_SLOTS];
static uint8_t s_raw_data[RAW_SLOTS][8];
static volatile bool s_raw_busy[RAW_SLOTS];
static uint32_t s_raw_next;
#define TX_EXTRA RAW_SLOTS
#else
#define TX_EXTRA 0
#endif

/* ---- locks ---- */

void co_port_lock_send(void) { xSemaphoreTake(s_send_mutex, portMAX_DELAY); }
void co_port_unlock_send(void) { xSemaphoreGive(s_send_mutex); }
void co_port_lock_od(void) { xSemaphoreTakeRecursive(s_od_mutex, portMAX_DELAY); }
void co_port_unlock_od(void) { xSemaphoreGiveRecursive(s_od_mutex); }
void co_port_enter_emcy(void) { portENTER_CRITICAL(&s_emcy_mux); }
void co_port_exit_emcy(void) { portEXIT_CRITICAL(&s_emcy_mux); }

/* ---- driver callbacks: ISR context, IRAM, internal-RAM data only (CONFIG_TWAI_ISR_CACHE_SAFE) ---- */

static bool IRAM_ATTR on_rx_done(twai_node_handle_t node, const twai_rx_done_event_data_t *edata, void *ctx)
{
    uint8_t buf[8] = {0};
    twai_frame_t frame = {.buffer = buf, .buffer_len = sizeof(buf)};
    BaseType_t woken = pdFALSE;

    if (twai_node_receive_from_isr(node, &frame) != ESP_OK || frame.header.ide) {
        return false; /* CANopen uses 11-bit identifiers only */
    }
    rx_item_t item = {
        .ident = (uint16_t)(frame.header.id & 0x7FF) | (frame.header.rtr ? 0x800 : 0),
        .dlc = frame.header.dlc > 8 ? 8 : (uint8_t)frame.header.dlc,
    };
    memcpy(item.data, buf, sizeof(buf));
    if (xQueueSendFromISR(s_rx_queue, &item, &woken) != pdTRUE) {
        s_rx_overflow++;
    }
    return woken == pdTRUE;
}

static bool IRAM_ATTR on_tx_done(twai_node_handle_t node, const twai_tx_done_event_data_t *edata, void *ctx)
{
    CO_CANmodule_t *m = s_module;
    const twai_frame_t *f = edata->done_tx_frame;

    if ((uintptr_t)f >= (uintptr_t)m->txArray && (uintptr_t)f < (uintptr_t)(m->txArray + m->txSize)) {
        CO_CANtx_t *buffer = (CO_CANtx_t *)((uintptr_t)f - offsetof(CO_CANtx_t, frame));
        buffer->bufferFull = false;
        __atomic_sub_fetch(&m->CANtxCount, 1, __ATOMIC_SEQ_CST);
        if (edata->is_tx_success) {
            m->firstCANtxMessage = false;
        }
    }
#if CONFIG_CANDIDATE_CAN_SELF_TEST
    else if (f >= s_raw_frames && f < s_raw_frames + RAW_SLOTS) {
        s_raw_busy[f - s_raw_frames] = false;
    }
#endif
    return false;
}

static bool IRAM_ATTR on_state_change(twai_node_handle_t node, const twai_state_change_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;

    if (edata->new_sta == TWAI_ERROR_BUS_OFF) {
        s_bus_off_pending = true;
        rx_item_t item = {.bus_off = 1};
        xQueueSendFromISR(s_rx_queue, &item, &woken);
    }
    return woken == pdTRUE;
}

/* ---- RX dispatch ---- */

static void dispatch_frame(const rx_item_t *item)
{
    CO_CANmodule_t *m = s_module;
    CO_CANrxMsg_t msg = {.ident = item->ident, .DLC = item->dlc};

    memcpy(msg.data, item->data, sizeof(msg.data));
#if CONFIG_CANDIDATE_CAN_SELF_TEST
    if (s_tap != NULL) {
        s_tap(item->ident, item->dlc, item->data);
    }
#endif
    uint16_t delay_ms = s_rx_delay_ms;
    if (delay_ms > 0 && item->ident == s_rx_delay_ident) {
        /* one tick more: a delay of n ticks ends up to one tick early. All reception waits, the RX mutex is held. */
        vTaskDelay(pdMS_TO_TICKS(delay_ms) + 1);
    }
    if (m == NULL || !m->CANnormal) {
        return;
    }
    for (uint16_t i = 0; i < m->rxSize; i++) {
        CO_CANrx_t *rx = &m->rxArray[i];
        if (rx->CANrx_callback != NULL && ((item->ident ^ rx->ident) & rx->mask) == 0U) {
            rx->CANrx_callback(rx->object, &msg);
            break;
        }
    }
}

/* The IDF driver connects the pad of the RX pin to the TWAI RX signal at node creation (gpio_matrix_input). */
static void restore_rx_signal(void)
{
    if (s_rx_forced_recessive) {
        esp_rom_gpio_connect_in_signal(BOARD_PIN_CAN_RX, TWAI_RX_IDX, false);
        s_rx_forced_recessive = false;
    }
}

void co_port_set_rx_delay(uint16_t ident, uint16_t ms)
{
    s_rx_delay_ms = 0; /* ident first, then the delay, so that the dispatch task never sees a half-set pair */
    s_rx_delay_ident = ident;
    s_rx_delay_ms = ms;
}

void co_port_force_bus_off(void)
{
    s_rx_forced_until_us = esp_timer_get_time() + FORCED_BUS_OFF_TIMEOUT_US;
    esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT, TWAI_RX_IDX, false);
    s_rx_forced_recessive = true;
}

static void dispatch_task(void *arg)
{
    for (;;) {
        rx_item_t item;
        if (xQueueReceive(s_rx_queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        xSemaphoreTake(s_rx_mutex, portMAX_DELAY);
        if (item.bus_off) {
            restore_rx_signal();
            if (s_running && s_node != NULL) {
                esp_err_t err = twai_node_recover(s_node);
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "bus-off recovery failed: %s", esp_err_to_name(err));
                }
            }
        } else {
            dispatch_frame(&item);
        }
        xSemaphoreGive(s_rx_mutex);
    }
}

void co_port_init(void)
{
    if (s_rx_queue != NULL) {
        return;
    }
    s_send_mutex = xSemaphoreCreateMutex();
    s_rx_mutex = xSemaphoreCreateMutex();
    s_od_mutex = xSemaphoreCreateRecursiveMutex();
    s_rx_queue = xQueueCreate(RX_QUEUE_LEN, sizeof(rx_item_t));
    configASSERT(s_send_mutex && s_rx_mutex && s_od_mutex && s_rx_queue);
    xTaskCreatePinnedToCore(dispatch_task, "co_rx", DISPATCH_TASK_STACK, NULL, DISPATCH_TASK_PRIO, NULL, CO_APP_TASK_CORE);
}

/* ---- CO_driver interface ---- */

bool co_port_bitrate_supported(uint16_t kbit)
{
    switch (kbit) {
    case 20: case 50: case 125: case 250: case 500: case 800: case 1000: /* 10 kbit/s: TWAI prescaler range */
        return true;
    default:
        return false;
    }
}

void CO_CANsetConfigurationMode(void *CANptr)
{
    (void)CANptr;
}

void CO_CANsetNormalMode(CO_CANmodule_t *CANmodule)
{
    if (s_node != NULL && !s_running) {
        if (twai_node_enable(s_node) == ESP_OK) {
            s_running = true;
        } else {
            ESP_LOGE(TAG, "twai_node_enable failed");
        }
    }
    CANmodule->CANnormal = s_running;
}

void CO_CANmodule_disable(CO_CANmodule_t *CANmodule)
{
    if (s_rx_queue == NULL) {
        return; /* nothing initialised yet */
    }
    xSemaphoreTake(s_rx_mutex, portMAX_DELAY);
    xSemaphoreTake(s_send_mutex, portMAX_DELAY);
    restore_rx_signal();
    if (CANmodule != NULL) {
        CANmodule->CANnormal = false;
    }
    if (s_node != NULL) {
        s_running = false;
        twai_node_disable(s_node); /* fails if the node is already off (bus-off), delete works anyway */
        twai_node_delete(s_node);
        s_node = NULL;
    }
    xQueueReset(s_rx_queue);
    xSemaphoreGive(s_send_mutex);
    xSemaphoreGive(s_rx_mutex);
}

CO_ReturnError_t CO_CANmodule_init(CO_CANmodule_t *CANmodule, void *CANptr, CO_CANrx_t rxArray[], uint16_t rxSize,
                                   CO_CANtx_t txArray[], uint16_t txSize, uint16_t CANbitRate)
{
    if (CANmodule == NULL || rxArray == NULL || txArray == NULL) {
        return CO_ERROR_ILLEGAL_ARGUMENT;
    }
    if (!co_port_bitrate_supported(CANbitRate)) {
        return CO_ERROR_ILLEGAL_BAUDRATE;
    }
    co_port_init();
    CO_CANmodule_disable(CANmodule);

    xSemaphoreTake(s_rx_mutex, portMAX_DELAY);
    xSemaphoreTake(s_send_mutex, portMAX_DELAY);

    CANmodule->CANptr = CANptr;
    CANmodule->rxArray = rxArray;
    CANmodule->rxSize = rxSize;
    CANmodule->txArray = txArray;
    CANmodule->txSize = txSize;
    CANmodule->CANerrorStatus = 0;
    CANmodule->CANnormal = false;
    CANmodule->useCANrxFilters = false; /* matching is done in software */
    CANmodule->bufferInhibitFlag = false;
    CANmodule->firstCANtxMessage = true;
    CANmodule->CANtxCount = 0U;
    CANmodule->errOld = 0U;
    CANmodule->txOverflowSeen = false;
    s_rx_overflow = 0;
    s_bus_off_pending = false;
    s_bus_off_reported = false;

    for (uint16_t i = 0U; i < rxSize; i++) {
        rxArray[i].ident = 0U;
        rxArray[i].mask = 0xFFFFU;
        rxArray[i].object = NULL;
        rxArray[i].CANrx_callback = NULL;
    }
    for (uint16_t i = 0U; i < txSize; i++) {
        txArray[i].bufferFull = false;
    }
    s_module = CANmodule;

    twai_onchip_node_config_t cfg = {
        .io_cfg = {
            .tx = BOARD_PIN_CAN_TX,
            .rx = BOARD_PIN_CAN_RX,
            .quanta_clk_out = -1,
            .bus_off_indicator = -1,
        },
        .bit_timing = {.bitrate = (uint32_t)CANbitRate * 1000U},
        .fail_retry_cnt = -1,
        .tx_queue_depth = (uint32_t)txSize + TX_EXTRA,
#if CONFIG_CANDIDATE_CAN_SELF_TEST
        .flags = {.enable_self_test = 1, .enable_loopback = 1},
#endif
    };
    twai_event_callbacks_t cbs = {
        .on_tx_done = on_tx_done,
        .on_rx_done = on_rx_done,
        .on_state_change = on_state_change,
    };
#if CONFIG_CANDIDATE_CO_CORE >= 0
    configASSERT(xPortGetCoreID() == CONFIG_CANDIDATE_CO_CORE); /* the TWAI interrupt is allocated on the calling core */
#endif
    esp_err_t err = twai_new_node_onchip(&cfg, &s_node);
    if (err == ESP_OK) {
        err = twai_node_register_event_callbacks(s_node, &cbs, NULL);
    }
    s_active_kbit = err == ESP_OK ? CANbitRate : 0;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI node setup failed: %s", esp_err_to_name(err));
        if (s_node != NULL) {
            twai_node_delete(s_node);
            s_node = NULL;
        }
    }

    xSemaphoreGive(s_send_mutex);
    xSemaphoreGive(s_rx_mutex);
    return err == ESP_OK ? CO_ERROR_NO : CO_ERROR_ILLEGAL_BAUDRATE;
}

CO_ReturnError_t CO_CANrxBufferInit(CO_CANmodule_t *CANmodule, uint16_t index, uint16_t ident, uint16_t mask, bool_t rtr,
                                    void *object, void (*CANrx_callback)(void *object, void *message))
{
    if ((CANmodule == NULL) || (object == NULL) || (CANrx_callback == NULL) || (index >= CANmodule->rxSize)) {
        return CO_ERROR_ILLEGAL_ARGUMENT;
    }
    CO_CANrx_t *buffer = &CANmodule->rxArray[index];

    buffer->object = object;
    buffer->CANrx_callback = CANrx_callback;
    buffer->ident = ident & 0x07FFU;
    if (rtr) {
        buffer->ident |= 0x0800U;
    }
    buffer->mask = (mask & 0x07FFU) | 0x0800U;
    return CO_ERROR_NO;
}

CO_CANtx_t *CO_CANtxBufferInit(CO_CANmodule_t *CANmodule, uint16_t index, uint16_t ident, bool_t rtr, uint8_t noOfBytes,
                               bool_t syncFlag)
{
    if ((CANmodule == NULL) || (index >= CANmodule->txSize)) {
        return NULL;
    }
    CO_CANtx_t *buffer = &CANmodule->txArray[index];

    buffer->ident = ident & 0x07FFU;
    buffer->rtr = rtr;
    buffer->DLC = noOfBytes;
    buffer->bufferFull = false;
    buffer->syncFlag = syncFlag;
    return buffer;
}

CO_ReturnError_t CO_CANsend(CO_CANmodule_t *CANmodule, CO_CANtx_t *buffer)
{
    CO_ReturnError_t err = CO_ERROR_NO;

    CO_LOCK_CAN_SEND(CANmodule);
    if (buffer->bufferFull) {
        if (!CANmodule->firstCANtxMessage) {
            /* don't set error, if bootup message is still on buffers */
            CANmodule->CANerrorStatus |= CO_CAN_ERRTX_OVERFLOW;
        }
        err = CO_ERROR_TX_OVERFLOW;
    } else if (!s_running || s_node == NULL) {
        err = CO_ERROR_INVALID_STATE;
    } else {
        buffer->bufferFull = true;
        __atomic_add_fetch(&CANmodule->CANtxCount, 1, __ATOMIC_SEQ_CST);
        buffer->frame = (twai_frame_t){
            .header = {.id = buffer->ident, .dlc = buffer->DLC, .rtr = buffer->rtr},
            .buffer = buffer->data,
            .buffer_len = buffer->rtr ? 0 : buffer->DLC,
        };
        if (twai_node_transmit(s_node, &buffer->frame, 0) != ESP_OK) {
            /* queue full or node bus-off: the frame is not queued */
            buffer->bufferFull = false;
            __atomic_sub_fetch(&CANmodule->CANtxCount, 1, __ATOMIC_SEQ_CST);
            err = CO_ERROR_TX_OVERFLOW;
        }
    }
    CO_UNLOCK_CAN_SEND(CANmodule);

    return err;
}

void CO_CANclearPendingSyncPDOs(CO_CANmodule_t *CANmodule)
{
    /* Frames already queued in the driver cannot be taken back. SYNC is not used. */
    (void)CANmodule;
}

void CO_CANmodule_process(CO_CANmodule_t *CANmodule)
{
    uint16_t rxErrors = 0;
    uint16_t txErrors = 0;
    uint16_t overflow = s_rx_overflow != 0 ? 1 : 0;
    twai_node_status_t status;

    if (s_rx_forced_recessive && esp_timer_get_time() > s_rx_forced_until_us) {
        /* a node that sends nothing (heartbeat off) never gets bus-off and would stay deaf */
        restore_rx_signal();
    }
    if (s_node != NULL && twai_node_get_info(s_node, &status, NULL) == ESP_OK) {
        rxErrors = status.rx_error_count;
        txErrors = (status.state == TWAI_ERROR_BUS_OFF) ? 256 : status.tx_error_count;
        if (s_bus_off_pending) {
            if (status.state == TWAI_ERROR_BUS_OFF) {
                txErrors = 255; /* not reported while the node cannot send */
                s_bus_off_reported = false; /* a second bus-off right after the recovery is reported again */
            } else if (!s_bus_off_reported) {
                txErrors = 256;
                s_bus_off_reported = true;
            } else {
                s_bus_off_pending = false;
                s_bus_off_reported = false;
            }
        }
    }

    uint32_t err = ((uint32_t)txErrors << 16) | ((uint32_t)rxErrors << 8) | overflow;

    /* CO_CAN_ERRTX_OVERFLOW is set by CO_CANsend(), no error counter changes with it. So it is handled here and not
     * in the block below, which is entered only when an error counter has changed: on a bus without errors the flag
     * would never be cleared there. Clear it when all pending CAN frames are sent and the transmitter is not passive,
     * but not before CO_EM_process() has seen it once (CO_process() calls it after this function). */
    if ((CANmodule->CANerrorStatus & CO_CAN_ERRTX_OVERFLOW) == 0U) {
        CANmodule->txOverflowSeen = false;
    } else if (!CANmodule->txOverflowSeen) {
        CANmodule->txOverflowSeen = true;
    } else if ((CANmodule->CANtxCount == 0U) && (txErrors < 128U)) {
        CANmodule->CANerrorStatus &= 0xFFFFU ^ CO_CAN_ERRTX_OVERFLOW;
        CANmodule->txOverflowSeen = false;
    }

    if (CANmodule->errOld != err) {
        uint16_t statusBits = CANmodule->CANerrorStatus;

        CANmodule->errOld = err;

        if (txErrors >= 256U) {
            statusBits |= CO_CAN_ERRTX_BUS_OFF;
        } else {
            statusBits &= 0xFFFF
                          ^ (CO_CAN_ERRTX_BUS_OFF | CO_CAN_ERRRX_WARNING | CO_CAN_ERRRX_PASSIVE | CO_CAN_ERRTX_WARNING
                             | CO_CAN_ERRTX_PASSIVE);
            if (rxErrors >= 128) {
                statusBits |= CO_CAN_ERRRX_WARNING | CO_CAN_ERRRX_PASSIVE;
            } else if (rxErrors >= 96) {
                statusBits |= CO_CAN_ERRRX_WARNING;
            }
            if (txErrors >= 128) {
                statusBits |= CO_CAN_ERRTX_WARNING | CO_CAN_ERRTX_PASSIVE;
            } else if (txErrors >= 96) {
                statusBits |= CO_CAN_ERRTX_WARNING;
            }
        }
        if (overflow != 0) {
            statusBits |= CO_CAN_ERRRX_OVERFLOW;
        }
        CANmodule->CANerrorStatus = statusBits;
    }
}

/* ---- self-test hooks ---- */

#if CONFIG_CANDIDATE_CAN_SELF_TEST
void co_port_set_rx_tap(co_port_rx_tap_t cb)
{
    s_tap = cb;
}

uint16_t co_port_active_bitrate_kbit(void)
{
    return s_active_kbit;
}

esp_err_t co_port_send_raw(uint16_t id, const uint8_t *data, uint8_t dlc)
{
    if (dlc > 8) {
        return ESP_ERR_INVALID_ARG;
    }
    for (int waited = 0;; waited++) {
        xSemaphoreTake(s_send_mutex, portMAX_DELAY);
        uint32_t slot = s_raw_next % RAW_SLOTS;
        if (!s_running || s_node == NULL) {
            xSemaphoreGive(s_send_mutex);
            return ESP_ERR_INVALID_STATE;
        }
        if (!s_raw_busy[slot]) {
            s_raw_next++;
            memcpy(s_raw_data[slot], data, dlc);
            s_raw_frames[slot] = (twai_frame_t){
                .header = {.id = id, .dlc = dlc},
                .buffer = s_raw_data[slot],
                .buffer_len = dlc,
            };
            s_raw_busy[slot] = true;
            esp_err_t err = twai_node_transmit(s_node, &s_raw_frames[slot], 0);
            if (err != ESP_OK) {
                s_raw_busy[slot] = false;
            }
            xSemaphoreGive(s_send_mutex);
            return err;
        }
        xSemaphoreGive(s_send_mutex);
        if (waited >= 100) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }
}
#endif
