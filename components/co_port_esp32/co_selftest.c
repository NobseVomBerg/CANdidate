/*
 * On-board CAN self test (self-test build only, no transceiver needed). Design: docs/milestones/M1-port-design.md.
 *
 * The controller runs in self-test + loopback mode, so every frame it sends is received again. The test plays the
 * bus partner: it sends requests with co_port_send_raw() (they reach the node through the loopback) and watches all
 * frames through the RX tap. Three stages, separated by restarts, are tracked in RTC memory.
 */

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_CAN_SELF_TEST

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "co_app.h"
#include "OD.h"
#include "persist.h"
#include "version.h"

#define FLOOD_ID 0x1F0
#define FLOOD_FRAMES 200
#define RTC_MAGIC 0x5E1F7E57u

static const char *TAG = "selftest";

typedef struct {
    uint16_t id;
    uint8_t dlc;
    uint8_t data[8];
    int64_t t_us;
} frame_t;

typedef struct {
    uint32_t magic;
    uint32_t stage;
    uint32_t failed;
} rtc_state_t;

static RTC_NOINIT_ATTR rtc_state_t s_rtc;
static QueueHandle_t s_queue;
static volatile uint32_t s_flood_count;
static volatile uint8_t s_flood_seen[FLOOD_FRAMES];
static uint8_t s_node_id;
static volatile bool s_writer_run;
static volatile uint32_t s_writer_count;

static void tap(uint16_t id, uint8_t dlc, const uint8_t *data)
{
    if (id == FLOOD_ID && dlc == 2) {
        uint32_t seq = data[0] | ((uint32_t)data[1] << 8);
        if (seq < FLOOD_FRAMES) {
            s_flood_seen[seq]++;
        }
        s_flood_count++;
        return;
    }
    frame_t f = {.id = id, .dlc = dlc, .t_us = esp_timer_get_time()};
    memcpy(f.data, data, 8);
    xQueueSend(s_queue, &f, 0);
}

static void __attribute__((format(printf, 4, 5))) report(int n, const char *name, bool ok, const char *fmt, ...)
{
    char info[96] = "";
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(info, sizeof(info), fmt, ap);
    va_end(ap);
    if (ok) {
        ESP_LOGI(TAG, "SELFTEST %d %s: ok%s%s", n, name, info[0] ? " " : "", info);
    } else {
        s_rtc.failed++;
        ESP_LOGE(TAG, "SELFTEST %d %s: FAIL %s", n, name, info);
    }
}

/* Waits for a frame with this ID (and, if given, data[0] / minimum DLC); older frames are discarded. */
static bool wait_frame(uint16_t id, int dlc_min, int first_byte, uint32_t timeout_ms, frame_t *out)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;

    for (;;) {
        int64_t left_us = deadline - esp_timer_get_time();
        frame_t f;
        if (left_us <= 0 || xQueueReceive(s_queue, &f, pdMS_TO_TICKS(left_us / 1000) + 1) != pdTRUE) {
            return false;
        }
        if (f.id == id && f.dlc >= dlc_min && (first_byte < 0 || f.data[0] == first_byte)) {
            *out = f;
            return true;
        }
    }
}

static bool wait_bootup(uint8_t node_id, uint32_t timeout_ms)
{
    frame_t f;
    return wait_frame(0x700 + node_id, 1, 0, timeout_ms, &f);
}

/* Time between two consecutive heartbeats, in ms, or -1 */
static int heartbeat_period_ms(uint32_t timeout_ms)
{
    frame_t a, b;

    if (!wait_frame(0x700 + s_node_id, 1, -1, timeout_ms, &a) || a.data[0] == 0) {
        return -1;
    }
    if (!wait_frame(0x700 + s_node_id, 1, -1, timeout_ms, &b)) {
        return -1;
    }
    return (int)((b.t_us - a.t_us) / 1000);
}

/* Expedited SDO read. Returns 0 and the value, or the abort code (never 0), or 1 on timeout / bad response. */
static uint32_t sdo_read_u32(uint16_t index, uint8_t sub, uint32_t *value)
{
    uint8_t req[8] = {0x40, index & 0xFF, index >> 8, sub};
    frame_t f;

    xQueueReset(s_queue);
    if (co_port_send_raw(0x600 + s_node_id, req, 8) != ESP_OK || !wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
        return 1;
    }
    if (f.data[0] == 0x80) {
        return f.data[4] | (f.data[5] << 8) | (f.data[6] << 16) | ((uint32_t)f.data[7] << 24);
    }
    if ((f.data[0] & 0xE3) != 0x43) { /* expedited upload response, size indicated */
        return 1;
    }
    *value = f.data[4] | (f.data[5] << 8) | (f.data[6] << 16) | ((uint32_t)f.data[7] << 24);
    return 0;
}

static bool sdo_write_u16(uint16_t index, uint8_t sub, uint16_t value)
{
    uint8_t req[8] = {0x2B, index & 0xFF, index >> 8, sub, value & 0xFF, value >> 8};
    frame_t f;

    xQueueReset(s_queue);
    return co_port_send_raw(0x600 + s_node_id, req, 8) == ESP_OK && wait_frame(0x580 + s_node_id, 8, 0x60, 500, &f);
}

static bool near(int measured, int expected)
{
    return measured >= expected * 80 / 100 && measured <= expected * 120 / 100;
}

static void nvs_writer_task(void *arg)
{
    uint8_t v = 0;

    while (s_writer_run) {
        v ^= 1; /* a changed value, so NVS really writes flash */
        if (persist_set_led_state(v) == ESP_OK) {
            s_writer_count++;
        }
    }
    persist_set_led_state(0);
    vTaskDelete(NULL);
}

static void stage0_bus_steps(void)
{
    uint32_t v, abort_code;
    int period;
    uint16_t hb_od = 0;

    /* 1: boot-up and heartbeat at the period of 0x1017 */
    OD_get_u16(OD_ENTRY_H1017_producerHeartbeatTime, 0, &hb_od, true);
    bool boot = wait_bootup(s_node_id, 3000);
    period = heartbeat_period_ms(3000);
    report(1, "bootup+heartbeat", boot && hb_od > 0 && near(period, hb_od),
           "boot=%d period=%d ms, 0x1017=%u ms", boot, period, hb_od);

    /* 2: SDO read 0x1000:00 and 0x1018:01..04 */
    uint32_t id[5] = {0};
    bool ok = sdo_read_u32(0x1000, 0, &id[0]) == 0;
    for (int sub = 1; sub <= 4; sub++) {
        ok = ok && sdo_read_u32(0x1018, sub, &id[sub]) == 0;
    }
    ok = ok && id[3] != 0 && id[3] == version_running() && id[4] == persist_get_serial();
    report(2, "sdo read identity", ok, "0x1000=0x%08lx vendor=0x%lx product=0x%lx rev=0x%08lx (%s) serial=0x%08lx",
           (unsigned long)id[0], (unsigned long)id[1], (unsigned long)id[2], (unsigned long)id[3],
           version_running_str(), (unsigned long)id[4]);

    /* 3: SDO write 0x1017 changes the heartbeat period, a missing object is aborted with 0x06020000 */
    bool wrote = sdo_write_u16(0x1017, 0, 500);
    period = heartbeat_period_ms(3000);
    abort_code = sdo_read_u32(0x5FFF, 0, &v);
    report(3, "sdo write+abort", wrote && near(period, 500) && abort_code == 0x06020000,
           "write=%d period=%d ms (want 500) abort=0x%08lx", wrote, period, (unsigned long)abort_code);

    /* 4: NMT reset communication gives a new boot-up message */
    uint8_t nmt[2] = {0x82, s_node_id};
    xQueueReset(s_queue);
    bool sent = co_port_send_raw(0x000, nmt, 2) == ESP_OK;
    report(4, "nmt reset communication", sent && wait_bootup(s_node_id, 3000), "%s", "");

    /* 5: 200 frames while NVS is written in a loop, all must arrive */
    CO_t *co = co_app_get();
    memset((void *)s_flood_seen, 0, sizeof(s_flood_seen));
    s_flood_count = 0;
    s_writer_count = 0;
    s_writer_run = true;
    xTaskCreate(nvs_writer_task, "st_nvs", 3072, NULL, 3, NULL);
    vTaskDelay(pdMS_TO_TICKS(50));
    int send_errors = 0;
    for (int seq = 0; seq < FLOOD_FRAMES; seq++) {
        uint8_t d[2] = {seq & 0xFF, seq >> 8};
        if (co_port_send_raw(FLOOD_ID, d, 2) != ESP_OK) {
            send_errors++;
        }
    }
    for (int i = 0; i < 200 && s_flood_count < FLOOD_FRAMES; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_writer_run = false;
    vTaskDelay(pdMS_TO_TICKS(100));
    int missing = 0, dup = 0;
    for (int seq = 0; seq < FLOOD_FRAMES; seq++) {
        missing += s_flood_seen[seq] == 0;
        dup += s_flood_seen[seq] > 1;
    }
    bool rx_overflow = (co->CANmodule->CANerrorStatus & CO_CAN_ERRRX_OVERFLOW) != 0;
    report(5, "flood during nvs writes",
           send_errors == 0 && missing == 0 && dup == 0 && s_flood_count == FLOOD_FRAMES && s_writer_count > 0 && !rx_overflow,
           "received=%lu/%d missing=%d dup=%d send_errors=%d nvs_writes=%lu rx_overflow=%d",
           (unsigned long)s_flood_count, FLOOD_FRAMES, missing, dup, send_errors, (unsigned long)s_writer_count,
           rx_overflow);
}

static void restart_in_stage(uint32_t stage)
{
    s_rtc.stage = stage;
    ESP_LOGI(TAG, "restarting for stage %lu", (unsigned long)stage);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

static void selftest_task(void *arg)
{
    s_node_id = persist_get_node_id();
    ESP_LOGI(TAG, "SELFTEST stage %lu start: node-ID 0x%02x, %u kbit/s", (unsigned long)s_rtc.stage, s_node_id,
             persist_get_bitrate_kbit());

    switch (s_rtc.stage) {
    case 0:
        if (s_node_id != PERSIST_DEFAULT_NODE_ID || persist_get_bitrate_kbit() != PERSIST_DEFAULT_BITRATE_KBIT) {
            /* left over from an interrupted run */
            ESP_LOGW(TAG, "NVS holds node-ID/bitrate of an earlier run, restoring the defaults first");
            persist_set_node_id(PERSIST_DEFAULT_NODE_ID);
            persist_set_bitrate_kbit(PERSIST_DEFAULT_BITRATE_KBIT);
            restart_in_stage(0);
        }
        stage0_bus_steps();
        persist_set_node_id(0x11);
        persist_set_bitrate_kbit(250);
        restart_in_stage(1);
        break;

    case 1: {
        bool ok = s_node_id == 0x11 && persist_get_bitrate_kbit() == 250 && wait_bootup(0x11, 3000);
        report(6, "restart with node-ID 0x11 / 250 kbit/s", ok, "node-ID 0x%02x, %u kbit/s", s_node_id,
               persist_get_bitrate_kbit());
        persist_set_node_id(PERSIST_DEFAULT_NODE_ID);
        persist_set_bitrate_kbit(PERSIST_DEFAULT_BITRATE_KBIT);
        restart_in_stage(2);
        break;
    }

    case 2: {
        bool ok = s_node_id == PERSIST_DEFAULT_NODE_ID && persist_get_bitrate_kbit() == PERSIST_DEFAULT_BITRATE_KBIT
                  && wait_bootup(PERSIST_DEFAULT_NODE_ID, 3000);
        report(7, "values restored", ok, "node-ID 0x%02x, %u kbit/s", s_node_id, persist_get_bitrate_kbit());
        if (s_rtc.failed == 0) {
            ESP_LOGI(TAG, "SELFTEST PASS");
        } else {
            ESP_LOGE(TAG, "SELFTEST FAIL (%lu steps failed)", (unsigned long)s_rtc.failed);
        }
        s_rtc.stage = 3;
        break;
    }
    }
    vTaskDelete(NULL);
}

void co_selftest_start(void)
{
    /* Only a software restart inside a run continues it; reset button, flashing and power-on start a new run. */
    if (esp_reset_reason() != ESP_RST_SW || s_rtc.magic != RTC_MAGIC || s_rtc.stage > 2) {
        s_rtc.stage = 0;
        s_rtc.failed = 0;
    }
    s_rtc.magic = RTC_MAGIC;

    s_queue = xQueueCreate(64, sizeof(frame_t));
    configASSERT(s_queue);
    co_port_set_rx_tap(tap);
    xTaskCreate(selftest_task, "selftest", 4096, NULL, 4, NULL);
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
