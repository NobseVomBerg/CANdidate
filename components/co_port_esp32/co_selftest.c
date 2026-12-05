/*
 * On-board CAN self test framework (self-test build only, no transceiver needed). Design: docs/milestones/M1-port-design.md
 * and M3-bootloader-app.md.
 *
 * The controller runs in self-test + loopback mode, so every frame it sends is received again. The test plays the
 * bus partner: it sends requests with co_port_send_raw() (they reach the node through the loopback) and watches all
 * frames through the RX tap. A run consists of stages separated by restarts, and some stages run in the BL, some in the
 * FW. The stage is kept in NVS (namespace selftest), so it survives the change of app. The steps of a stage are in the
 * app (selftest_app_run()).
 */

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_CAN_SELF_TEST

#include "co_selftest.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"

#include "board.h"
#include "co_app.h"
#include "fwstate.h"
#include "persist.h"

#define STAGE_DONE 99

static const char *TAG = "selftest";

static QueueHandle_t s_queue;
static uint32_t s_stage;
static uint32_t s_failed;
static uint8_t s_node_id;
static volatile uint16_t s_flood_id; /* 0: off */
static volatile uint32_t s_flood_count;
static volatile uint8_t s_flood_seen[256];

static void tap(uint16_t id, uint8_t dlc, const uint8_t *data)
{
    if (s_flood_id != 0 && id == s_flood_id && dlc == 2) {
        uint32_t seq = data[0] | ((uint32_t)data[1] << 8);
        if (seq < sizeof(s_flood_seen)) {
            s_flood_seen[seq]++;
        }
        s_flood_count++;
        return;
    }
    st_frame_t f = {.id = id, .dlc = dlc, .t_us = esp_timer_get_time()};

    memcpy(f.data, data, 8);
    xQueueSend(s_queue, &f, 0);
}

void st_report(int n, const char *name, bool ok, const char *fmt, ...)
{
    char info[96] = "";
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(info, sizeof(info), fmt, ap);
    va_end(ap);
    if (ok) {
        ESP_LOGI(TAG, "SELFTEST %d %s: ok%s%s", n, name, info[0] ? " " : "", info);
    } else {
        s_failed++;
        ESP_LOGE(TAG, "SELFTEST %d %s: FAIL %s", n, name, info);
    }
}

uint32_t st_stage(void)
{
    return s_stage;
}

void st_set_stage(uint32_t stage)
{
    s_stage = stage;
    persist_set_selftest(stage, s_failed);
}

void st_goto_stage(uint32_t stage)
{
    st_set_stage(stage);
    ESP_LOGI(TAG, "restarting for stage %lu", (unsigned long)stage);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

void st_finish(void)
{
    if (s_failed == 0) {
        ESP_LOGI(TAG, "SELFTEST PASS");
    } else {
        ESP_LOGE(TAG, "SELFTEST FAIL (%lu steps failed)", (unsigned long)s_failed);
    }
    st_set_stage(STAGE_DONE);
}

uint8_t st_node_id(void)
{
    return s_node_id;
}

void st_set_node_id(uint8_t node_id)
{
    s_node_id = node_id;
}

void st_queue_reset(void)
{
    xQueueReset(s_queue);
}

void st_flood_start(uint16_t id)
{
    memset((void *)s_flood_seen, 0, sizeof(s_flood_seen));
    s_flood_count = 0;
    s_flood_id = id;
}

void st_flood_stop(void)
{
    s_flood_id = 0;
}

uint32_t st_flood_count(void)
{
    return s_flood_count;
}

uint8_t st_flood_seen(uint32_t seq)
{
    return seq < sizeof(s_flood_seen) ? s_flood_seen[seq] : 0;
}

bool st_near(int measured, int expected)
{
    return measured >= expected * 80 / 100 && measured <= expected * 120 / 100;
}

/* Waits for a frame with this ID (and, if given, data[0] / minimum DLC); older frames are discarded. */
bool st_wait_frame(uint16_t id, int dlc_min, int first_byte, uint32_t timeout_ms, st_frame_t *out)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;

    for (;;) {
        int64_t left_us = deadline - esp_timer_get_time();
        st_frame_t f;
        if (left_us <= 0 || xQueueReceive(s_queue, &f, pdMS_TO_TICKS(left_us / 1000) + 1) != pdTRUE) {
            return false;
        }
        if (f.id == id && f.dlc >= dlc_min && (first_byte < 0 || f.data[0] == first_byte)) {
            *out = f;
            return true;
        }
    }
}

bool st_next_frame(uint32_t timeout_ms, st_frame_t *out)
{
    return xQueueReceive(s_queue, out, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

bool st_wait_bootup(uint8_t node_id, uint32_t timeout_ms)
{
    st_frame_t f;
    return st_wait_frame(0x700 + node_id, 1, 0, timeout_ms, &f);
}

/* True if any boot-up message (0x701..0x77F, first byte 0) arrives within timeout_ms */
bool st_any_bootup(uint32_t timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    st_frame_t f;

    xQueueReset(s_queue);
    for (;;) {
        int64_t left_us = deadline - esp_timer_get_time();
        if (left_us <= 0 || xQueueReceive(s_queue, &f, pdMS_TO_TICKS(left_us / 1000) + 1) != pdTRUE) {
            return false;
        }
        if (f.id > 0x700 && f.id <= 0x77F && f.dlc >= 1 && f.data[0] == 0) {
            return true;
        }
    }
}

/* Time between two consecutive heartbeats, in ms, or -1 */
int st_heartbeat_period_ms(uint32_t timeout_ms)
{
    st_frame_t a, b;

    if (!st_wait_frame(0x700 + s_node_id, 1, -1, timeout_ms, &a) || a.data[0] == 0) {
        return -1;
    }
    if (!st_wait_frame(0x700 + s_node_id, 1, -1, timeout_ms, &b)) {
        return -1;
    }
    return (int)((b.t_us - a.t_us) / 1000);
}

static uint32_t abort_code_of(const st_frame_t *f)
{
    return f->data[4] | (f->data[5] << 8) | (f->data[6] << 16) | ((uint32_t)f->data[7] << 24);
}

uint32_t st_sdo_read_u32(uint16_t index, uint8_t sub, uint32_t *value)
{
    uint8_t req[8] = {0x40, index & 0xFF, index >> 8, sub};
    st_frame_t f;

    xQueueReset(s_queue);
    if (co_port_send_raw(0x600 + s_node_id, req, 8) != ESP_OK || !st_wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
        return 1;
    }
    if (f.data[0] == 0x80) {
        return abort_code_of(&f);
    }
    if ((f.data[0] & 0xE3) != 0x43) { /* expedited upload response, size indicated */
        return 1;
    }
    uint32_t v = f.data[4] | (f.data[5] << 8) | (f.data[6] << 16) | ((uint32_t)f.data[7] << 24);
    int unused = (f.data[0] >> 2) & 3; /* bytes of the data field that carry no data */
    *value = unused ? v & ((1u << (8 * (4 - unused))) - 1) : v;
    return 0;
}

/* Segmented (or expedited) upload of a string object into out. Returns its length, or -1. */
int st_sdo_read_string(uint16_t index, uint8_t sub, char *out, size_t out_size)
{
    uint8_t req[8] = {0x40, index & 0xFF, index >> 8, sub};
    st_frame_t f;
    size_t len = 0;

    xQueueReset(s_queue);
    if (co_port_send_raw(0x600 + s_node_id, req, 8) != ESP_OK || !st_wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
        return -1;
    }
    if ((f.data[0] & 0xE3) == 0x43) { /* expedited, size indicated */
        len = 4 - ((f.data[0] >> 2) & 3);
        if (len >= out_size) {
            return -1;
        }
        memcpy(out, &f.data[4], len);
        out[len] = 0;
        return (int)len;
    }
    if (f.data[0] != 0x41) { /* segmented, size indicated */
        return -1;
    }
    for (int toggle = 0;; toggle ^= 1) {
        uint8_t next[8] = {0x60 | (toggle << 4)};
        if (co_port_send_raw(0x600 + s_node_id, next, 8) != ESP_OK
            || !st_wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
            return -1;
        }
        size_t n = 7 - ((f.data[0] >> 1) & 7);
        if ((f.data[0] & 0x10) != (toggle << 4) || (f.data[0] & 0xE0) != 0 || len + n >= out_size) {
            return -1;
        }
        memcpy(out + len, &f.data[1], n);
        len += n;
        if (f.data[0] & 1) {
            break;
        }
    }
    out[len] = 0;
    return (int)len;
}

static uint32_t sdo_write(uint8_t cs, uint16_t index, uint8_t sub, uint16_t value)
{
    uint8_t req[8] = {cs, index & 0xFF, index >> 8, sub, value & 0xFF, value >> 8};
    st_frame_t f;

    xQueueReset(s_queue);
    if (co_port_send_raw(0x600 + s_node_id, req, 8) != ESP_OK || !st_wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
        return 1;
    }
    if (f.data[0] == 0x80) {
        return abort_code_of(&f);
    }
    return f.data[0] == 0x60 ? 0 : 1;
}

uint32_t st_sdo_write_u8(uint16_t index, uint8_t sub, uint8_t value)
{
    return sdo_write(0x2F, index, sub, value);
}

uint32_t st_sdo_write_u16(uint16_t index, uint8_t sub, uint16_t value)
{
    return sdo_write(0x2B, index, sub, value);
}

bool st_lss(uint8_t cs, uint8_t b1, uint8_t b2, st_frame_t *reply)
{
    uint8_t d[8] = {cs, b1, b2};

    xQueueReset(s_queue);
    if (co_port_send_raw(0x7E5, d, 8) != ESP_OK) {
        return false;
    }
    if (reply == NULL) {
        vTaskDelay(pdMS_TO_TICKS(20)); /* the slave drops a request while it still handles the previous one */
        return true;
    }
    return st_wait_frame(0x7E4, 2, cs, 300, reply);
}

bool st_lss_inquire_node_id(int *node_id)
{
    st_frame_t f;

    if (!st_lss(0x5E, 0, 0, &f)) {
        return false;
    }
    *node_id = f.data[1];
    return true;
}

bool st_nmt_reset_communication(void)
{
    uint8_t nmt[2] = {0x82, s_node_id};

    xQueueReset(s_queue);
    return co_port_send_raw(0x000, nmt, 2) == ESP_OK;
}

/* Step 8: the bitrates twai_new_node_onchip accepts on this chip must be the list the LSS bit rate check uses. Runs
 * before the node exists (co_selftest_start), because the chip has one controller. */
static void probe_bitrates(void)
{
    static const uint16_t rates[] = {1000, 800, 500, 250, 125, 50, 20, 10};
    char accepted[48] = "", rejected[32] = "";
    bool consistent = true;

    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        twai_onchip_node_config_t cfg = {
            .io_cfg = {.tx = BOARD_PIN_CAN_TX, .rx = BOARD_PIN_CAN_RX, .quanta_clk_out = -1, .bus_off_indicator = -1},
            .bit_timing = {.bitrate = (uint32_t)rates[i] * 1000U},
            .tx_queue_depth = 1,
            .flags = {.enable_self_test = 1, .enable_loopback = 1},
        };
        twai_node_handle_t node = NULL;
        bool ok = twai_new_node_onchip(&cfg, &node) == ESP_OK;
        if (node != NULL) {
            twai_node_delete(node);
        }
        consistent = consistent && ok == co_port_bitrate_supported(rates[i]);
        char item[8];
        snprintf(item, sizeof(item), " %u", rates[i]);
        strlcat(ok ? accepted : rejected, item, ok ? sizeof(accepted) : sizeof(rejected));
    }
    st_report(8, "twai bitrates", consistent, "accepted:%s rejected:%s", accepted, rejected[0] ? rejected : " none");
}

static void selftest_task(void *arg)
{
    s_node_id = persist_get_node_id();
    ESP_LOGI(TAG, "SELFTEST stage %lu start in the %s: node-ID 0x%02x, %u kbit/s", (unsigned long)s_stage,
             fwstate_running_is_bl() ? "BL" : "FW", s_node_id, persist_get_bitrate_kbit());
    selftest_app_run(s_stage);
    vTaskDelete(NULL);
}

void co_selftest_start(void)
{
    /* Only a software restart inside a run continues it; reset button, flashing and power-on start a new run. */
    persist_get_selftest(&s_stage, &s_failed);
    if (esp_reset_reason() != ESP_RST_SW || s_stage >= STAGE_DONE) {
        s_stage = 0;
        s_failed = 0;
        persist_set_selftest(0, 0);
    }

    s_queue = xQueueCreate(64, sizeof(st_frame_t));
    configASSERT(s_queue);
    if (s_stage == 0 && !fwstate_running_is_bl()) {
        probe_bitrates();
    }
    co_port_set_rx_tap(tap);
    xTaskCreate(selftest_task, "selftest", 4096, NULL, 4, NULL);
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
