/*
 * M0 smoke test: raw CAN frames on the d1mini32 board.
 *
 * - sends ID 0x123 once per second (4-byte counter, big endian)
 * - echoes every received data frame with ID + 1
 *
 * Throw-away code, deleted after M1. It is the only place where pin numbers
 * and the bitrate are constants (see docs/milestones/M0-toolchain-hardware.md).
 */

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"

/* 1: no transceiver needed. The controller receives its own frames and needs
 *    no acknowledge; RX is taken from the TX pin. Received frames are logged,
 *    not echoed.
 * 0: real bus with transceiver. */
#define SELF_TEST      1

#define PIN_CAN_TX     17
#define PIN_CAN_RX     (SELF_TEST ? PIN_CAN_TX : 16)
#define BITRATE        500000
#define PERIODIC_ID    0x123
#define PERIOD_MS      1000
#define TX_QUEUE_DEPTH 8

static const char *TAG = "twai_smoke";

typedef struct {
    bool is_state;              /* true: state change, false: received frame */
    twai_error_state_t state;
    uint32_t id;
    bool ide;
    bool rtr;
    uint8_t dlc;
    uint8_t data[8];
} event_t;

static twai_node_handle_t s_node;
static QueueHandle_t s_events;

static bool on_rx_done(twai_node_handle_t node, const twai_rx_done_event_data_t *edata, void *ctx)
{
    uint8_t buf[8];
    twai_frame_t frame = {.buffer = buf, .buffer_len = sizeof(buf)};
    BaseType_t woken = pdFALSE;

    if (twai_node_receive_from_isr(node, &frame) == ESP_OK) {
        event_t ev = {0};
        ev.id = frame.header.id;
        ev.ide = frame.header.ide;
        ev.rtr = frame.header.rtr;
        ev.dlc = frame.header.dlc > 8 ? 8 : frame.header.dlc;
        memcpy(ev.data, buf, ev.dlc);
        xQueueSendFromISR(s_events, &ev, &woken);
    }
    return woken == pdTRUE;
}

static bool on_state_change(twai_node_handle_t node, const twai_state_change_event_data_t *edata, void *ctx)
{
    event_t ev = {0};
    BaseType_t woken = pdFALSE;

    ev.is_state = true;
    ev.state = edata->new_sta;
    xQueueSendFromISR(s_events, &ev, &woken);
    return woken == pdTRUE;
}

/* The driver keeps the frame pointer until the frame is sent, so frame and
 * data are static and a new frame is only queued when nothing is pending. */
static void send_frame(uint32_t id, bool ide, const uint8_t *data, uint8_t dlc)
{
    static uint8_t buf[8];
    static twai_frame_t frame;
    twai_node_status_t status;

    twai_node_get_info(s_node, &status, NULL);
    if (status.state == TWAI_ERROR_BUS_OFF || status.tx_queue_remaining < TX_QUEUE_DEPTH) {
        ESP_LOGW(TAG, "tx skipped: state=%d tec=%u rec=%u (frame pending: no ACK on the bus?)",
                 status.state, status.tx_error_count, status.rx_error_count);
        return;
    }

    memcpy(buf, data, dlc);
    memset(&frame, 0, sizeof(frame));
    frame.header.id = id;
    frame.header.ide = ide;
    frame.header.dlc = dlc;
    frame.buffer = buf;
    frame.buffer_len = dlc;

    esp_err_t err = twai_node_transmit(s_node, &frame, 100);
    if (err == ESP_OK) {
        err = twai_node_transmit_wait_all_done(s_node, 200);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "tx 0x%03lx: %s", (unsigned long)id, esp_err_to_name(err));
    }
}

void app_main(void)
{
    s_events = xQueueCreate(32, sizeof(event_t));

    twai_onchip_node_config_t cfg = {
        .io_cfg = {
            .tx = PIN_CAN_TX,
            .rx = PIN_CAN_RX,
            .quanta_clk_out = -1,
            .bus_off_indicator = -1,
        },
        .bit_timing = {.bitrate = BITRATE},
        .fail_retry_cnt = -1,
        .tx_queue_depth = TX_QUEUE_DEPTH,
        .flags = {
            .enable_self_test = SELF_TEST,
            .enable_loopback = SELF_TEST,
        },
    };
    ESP_ERROR_CHECK(twai_new_node_onchip(&cfg, &s_node));

    twai_event_callbacks_t cbs = {
        .on_rx_done = on_rx_done,
        .on_state_change = on_state_change,
    };
    ESP_ERROR_CHECK(twai_node_register_event_callbacks(s_node, &cbs, NULL));
    ESP_ERROR_CHECK(twai_node_enable(s_node));
    ESP_LOGI(TAG, "started: TX=GPIO%d RX=GPIO%d %d bit/s%s", PIN_CAN_TX, PIN_CAN_RX, BITRATE,
             SELF_TEST ? " (self test, no transceiver)" : "");

    uint32_t counter = 0;
    TickType_t next = xTaskGetTickCount() + pdMS_TO_TICKS(PERIOD_MS);

    for (;;) {
        event_t ev;
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = (TickType_t)(next - now) <= pdMS_TO_TICKS(PERIOD_MS) ? next - now : 0;

        if (xQueueReceive(s_events, &ev, wait) == pdTRUE) {
            if (ev.is_state) {
                ESP_LOGW(TAG, "state -> %d (0=active 1=warning 2=passive 3=bus-off)", ev.state);
                if (ev.state == TWAI_ERROR_BUS_OFF) {
                    twai_node_recover(s_node);
                }
            } else {
                ESP_LOGI(TAG, "rx 0x%03lx dlc=%u%s data=%02x %02x %02x %02x", (unsigned long)ev.id, ev.dlc,
                         ev.rtr ? " rtr" : "", ev.data[0], ev.data[1], ev.data[2], ev.data[3]);
                if (!SELF_TEST && !ev.rtr) {
                    send_frame(ev.id + 1, ev.ide, ev.data, ev.dlc);
                }
            }
            continue;
        }

        uint8_t data[4] = {counter >> 24, counter >> 16, counter >> 8, counter};
        send_frame(PERIODIC_ID, false, data, sizeof(data));
        counter++;
        next += pdMS_TO_TICKS(PERIOD_MS);
    }
}
