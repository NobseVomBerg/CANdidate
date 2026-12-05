/*
 * On-board CAN self test (self-test build only, no transceiver needed). Design: docs/milestones/M1-port-design.md.
 *
 * The controller runs in self-test + loopback mode, so every frame it sends is received again. The test plays the
 * bus partner: it sends requests with co_port_send_raw() (they reach the node through the loopback) and watches all
 * frames through the RX tap. Four stages, separated by restarts, are tracked in RTC memory:
 *   0  node-ID 0x10, 500 kbit/s: bus steps (M1 and M2), ends with the LED state 1 stored and node-ID 0x11 / 250 kbit/s
 *   1  checks node-ID 0x11 / 250 kbit/s and the restored LED, ends with node-ID 0xFF (unconfigured)
 *   2  checks the silent unconfigured node, finds it by fastscan, gives it node-ID 0x10
 *   3  checks the final state: node-ID 0x10, 500 kbit/s, LED state 0.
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
#include "esp_twai.h"
#include "esp_twai_onchip.h"

#include "board.h"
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
    uint32_t v = f.data[4] | (f.data[5] << 8) | (f.data[6] << 16) | ((uint32_t)f.data[7] << 24);
    int unused = (f.data[0] >> 2) & 3; /* bytes of the data field that carry no data */
    *value = unused ? v & ((1u << (8 * (4 - unused))) - 1) : v;
    return 0;
}

/* Segmented (or expedited) upload of a string object into out. Returns its length, or -1. */
static int sdo_read_string(uint16_t index, uint8_t sub, char *out, size_t out_size)
{
    uint8_t req[8] = {0x40, index & 0xFF, index >> 8, sub};
    frame_t f;
    size_t len = 0;

    xQueueReset(s_queue);
    if (co_port_send_raw(0x600 + s_node_id, req, 8) != ESP_OK || !wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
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
            || !wait_frame(0x580 + s_node_id, 8, -1, 500, &f)) {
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

static bool sdo_write_u8(uint16_t index, uint8_t sub, uint8_t value)
{
    uint8_t req[8] = {0x2F, index & 0xFF, index >> 8, sub, value};
    frame_t f;

    xQueueReset(s_queue);
    return co_port_send_raw(0x600 + s_node_id, req, 8) == ESP_OK && wait_frame(0x580 + s_node_id, 8, 0x60, 500, &f);
}

/* RPDO1 (default COB-ID 0x200 + node-ID) with one byte: 0x6200:01 */
static bool rpdo1_send(uint8_t value)
{
    return co_port_send_raw(0x200 + s_node_id, &value, 1) == ESP_OK;
}

/* LSS master request. With reply != NULL the answer with the same command specifier is awaited. */
static bool lss(uint8_t cs, uint8_t b1, uint8_t b2, frame_t *reply)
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
    return wait_frame(0x7E4, 2, cs, 300, reply);
}

static bool lss_inquire_node_id(int *node_id)
{
    frame_t f;

    if (!lss(0x5E, 0, 0, &f)) {
        return false;
    }
    *node_id = f.data[1];
    return true;
}

static bool nmt_reset_communication(void)
{
    uint8_t nmt[2] = {0x82, s_node_id};

    xQueueReset(s_queue);
    return co_port_send_raw(0x000, nmt, 2) == ESP_OK;
}

/* Waits until led_state in NVS has the value, up to timeout_ms */
static bool wait_stored_led(uint8_t value, uint32_t timeout_ms)
{
    for (uint32_t t = 0; t <= timeout_ms; t += 100) {
        if (persist_get_led_state() == value) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

/* True if any boot-up message (0x701..0x77F, first byte 0) arrives within timeout_ms */
static bool any_bootup(uint32_t timeout_ms)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    frame_t f;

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
    ok = ok && id[0] == 0x00020191 && id[2] == 0x43440001 && id[3] != 0 && id[3] == version_running()
         && id[4] == persist_get_serial();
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

/* 8: the bitrates twai_new_node_onchip accepts on this chip must be the list the LSS bit rate check uses. Runs before
 * the node exists (co_selftest_start), because the chip has one controller. */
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
    report(8, "twai bitrates", consistent, "accepted:%s rejected:%s", accepted, rejected[0] ? rejected : " none");
}

/* 9: identity and device info objects match their sources */
static void step_identity(void)
{
    uint32_t v;
    char name[16], sw[16], hw[16];
    bool ok = sdo_read_u32(0x1000, 0, &v) == 0 && v == 0x00020191;

    ok = ok && sdo_read_u32(0x1018, 2, &v) == 0 && v == 0x43440001;
    ok = ok && sdo_read_string(0x1008, 0, name, sizeof(name)) == 12 && strcmp(name, "CANdidate FW") == 0;
    ok = ok && sdo_read_string(0x100A, 0, sw, sizeof(sw)) > 0 && strcmp(sw, version_running_str()) == 0;
    char want_hw[12];
    snprintf(want_hw, sizeof(want_hw), "%u", persist_get_hw_variant());
    ok = ok && sdo_read_string(0x1009, 0, hw, sizeof(hw)) > 0 && strcmp(hw, want_hw) == 0;
    ok = ok && sdo_read_u32(0x2000, 1, &v) == 0 && v == persist_get_hw_variant();
    ok = ok && sdo_read_u32(0x2000, 3, &v) == 0 && v == version_running();
    ok = ok && sdo_read_u32(0x2000, 4, &v) == 0 && v == 1;
    report(9, "identity objects", ok, "name=\"%s\" sw=\"%s\" hw=\"%s\"", name, sw, hw);
}

/* 10: LED by SDO and RPDO1, debounced persistence. Leaves LED state 1 stored. */
static void step_led(void)
{
    uint32_t v = 99;
    bool sdo_ok = sdo_write_u8(0x6200, 1, 1) && sdo_read_u32(0x6200, 1, &v) == 0 && v == 1 && board_led_get();
    bool rpdo0 = rpdo1_send(0);
    vTaskDelay(pdMS_TO_TICKS(100));
    bool rpdo0_ok = rpdo0 && sdo_read_u32(0x6200, 1, &v) == 0 && v == 0 && !board_led_get();
    bool rpdo1 = rpdo1_send(1);
    vTaskDelay(pdMS_TO_TICKS(100));
    bool rpdo1_ok = rpdo1 && sdo_read_u32(0x6200, 1, &v) == 0 && v == 1 && board_led_get();
    bool not_yet = persist_get_led_state() == 0; /* written 2 s after the last change, not before */
    vTaskDelay(pdMS_TO_TICKS(2500));
    bool stored = persist_get_led_state() == 1;
    report(10, "led sdo+rpdo+persist", sdo_ok && rpdo0_ok && rpdo1_ok && not_yet && stored,
           "sdo=%d rpdo0=%d rpdo1=%d not_stored_early=%d stored=%d", sdo_ok, rpdo0_ok, rpdo1_ok, not_yet, stored);
}

/* 11: LSS configure node-ID 0x12 + store + reset communication, then back to 0x10 the same way */
static void step_lss_node_id(void)
{
    frame_t f;
    int inquired = -1;
    uint8_t node_ids[2] = {0x12, PERSIST_DEFAULT_NODE_ID};
    bool ok = true, boot[2] = {false, false}, stored[2] = {false, false};

    for (int i = 0; i < 2; i++) {
        ok = ok && lss(0x04, 1, 0, NULL); /* switch state global: configuration */
        if (i == 0) {
            ok = ok && lss_inquire_node_id(&inquired) && inquired == s_node_id;
        }
        ok = ok && lss(0x11, node_ids[i], 0, &f) && f.data[1] == 0;
        ok = ok && lss(0x17, 0, 0, &f) && f.data[1] == 0;
        stored[i] = persist_get_node_id() == node_ids[i];
        lss(0x04, 0, 0, NULL); /* back to waiting; the active node-ID changes with the reset below */
        ok = ok && nmt_reset_communication();
        boot[i] = wait_bootup(node_ids[i], 3000);
        s_node_id = node_ids[i];
        ok = ok && stored[i] && boot[i];
    }
    report(11, "lss node-id", ok, "inquired=0x%02x stored=%d/%d bootup=%d/%d", inquired, stored[0], stored[1], boot[0],
           boot[1]);
}

/* Switches the running node to the pending bitrate with "activate bit timing" and returns the time from the request
 * to the boot-up message in ms, or -1 */
static int lss_activate_bitrate(uint8_t table_index, uint16_t delay_ms, bool *accepted)
{
    frame_t f;
    uint8_t d[8] = {0x15, delay_ms & 0xFF, delay_ms >> 8};

    *accepted = lss(0x04, 1, 0, NULL) && lss(0x13, 0, table_index, &f) && f.data[1] == 0;
    if (!*accepted) {
        return -1;
    }
    xQueueReset(s_queue);
    int64_t start = esp_timer_get_time();
    if (co_port_send_raw(0x7E5, d, 8) != ESP_OK || !wait_frame(0x700 + s_node_id, 1, 0, 3000, &f)) {
        return -1;
    }
    return (int)((f.t_us - start) / 1000);
}

/* 12: LSS bit timing: unsupported rate refused, 250 kbit/s activated (not stored), 500 kbit/s activated again */
static void step_lss_bitrate(void)
{
    frame_t f;
    bool refused = lss(0x04, 1, 0, NULL) && lss(0x13, 0, 9, &f) && f.data[1] == 0xFF && f.data[2] == 1;
    bool acc250, acc500;
    int ms250 = lss_activate_bitrate(3, 200, &acc250);
    uint16_t at250 = co_port_active_bitrate_kbit();
    bool not_stored = persist_get_bitrate_kbit() == PERSIST_DEFAULT_BITRATE_KBIT;
    int ms500 = lss_activate_bitrate(2, 100, &acc500);
    uint16_t at500 = co_port_active_bitrate_kbit();
    /* the switch delay is applied before and after the switch: at least twice the delay of the request */
    bool ok = refused && acc250 && at250 == 250 && not_stored && ms250 >= 360 && ms250 < 2000 && acc500
              && at500 == 500 && ms500 >= 180 && ms500 < 2000;
    report(12, "lss bit timing", ok,
           "refused=%d 250: ok=%d active=%u %d ms; stored=%u; 500: ok=%d active=%u %d ms", refused, acc250, at250,
           ms250, persist_get_bitrate_kbit(), acc500, at500, ms500);
}

/* 13 (stage 1): the LED state comes back after the restart; then it goes to 0 and is stored */
static void step_led_restored(void)
{
    uint32_t v = 99;
    bool restored = sdo_read_u32(0x6200, 1, &v) == 0 && v == 1 && board_led_get() && persist_get_led_state() == 1;
    bool cleared = sdo_write_u8(0x6200, 1, 0) && !board_led_get() && wait_stored_led(0, 2500);
    report(13, "led restored+cleared", restored && cleared, "restored=%d (0x6200:01=%lu) cleared=%d", restored,
           (unsigned long)v, cleared);
}

/* 14 (stage 2): the node with node-ID 0xFF sends no boot-up and answers LSS */
static void step_unconfigured(void)
{
    bool silent = !any_bootup(1500);
    int inquired = -1;
    bool lss_ok = lss(0x04, 1, 0, NULL) && lss_inquire_node_id(&inquired) && inquired == 0xFF;
    report(14, "unconfigured node", silent && lss_ok, "silent=%d inquired=0x%02x", silent, inquired);
}

/* One acknowledged fastscan request? */
static bool fastscan_ack(uint32_t id, uint8_t bit_check, uint8_t sub, uint8_t next)
{
    uint8_t d[8] = {0x51, id & 0xFF, (id >> 8) & 0xFF, (id >> 16) & 0xFF, id >> 24, bit_check, sub, next};
    frame_t f;

    xQueueReset(s_queue);
    return co_port_send_raw(0x7E5, d, 8) == ESP_OK && wait_frame(0x7E4, 1, 0x4F, 25, &f);
}

/* 15 (stage 2): fastscan finds the LSS address, then node-ID 0x10 is configured and stored; leaving the LSS state
 * resets the communication on its own */
static void step_fastscan(void)
{
    lss(0x04, 0, 0, NULL); /* fastscan needs the waiting state */
    const uint32_t want[4] = {0, 0x43440001, version_running(), persist_get_serial()};
    uint32_t found[4] = {0};
    frame_t f;
    int inquired = -1;
    bool ok = fastscan_ack(0, 0x80, 0, 0); /* confirm */

    for (int sub = 0; ok && sub < 4; sub++) {
        uint32_t id = 0;
        for (int bit = 31; bit >= 0; bit--) {
            uint8_t next = bit == 0 ? (sub + 1) & 3 : sub;
            bool ack = fastscan_ack(id, bit, sub, next);
            if (bit == 0 && ack) {
                break; /* bit 0 is 0: the slave took the next sub-index already */
            }
            if (!ack) {
                id |= 1u << bit;
            }
            if (bit == 0) {
                ok = fastscan_ack(id, 0, sub, next); /* verify the complete number */
            }
        }
        found[sub] = id;
    }
    bool match = ok && memcmp(found, want, sizeof(found)) == 0;
    bool cfg = match && lss_inquire_node_id(&inquired) && inquired == 0xFF && lss(0x11, PERSIST_DEFAULT_NODE_ID, 0, &f)
               && f.data[1] == 0 && lss(0x17, 0, 0, &f) && f.data[1] == 0;
    bool stored = persist_get_node_id() == PERSIST_DEFAULT_NODE_ID;
    xQueueReset(s_queue);
    lss(0x04, 0, 0, NULL);
    s_node_id = PERSIST_DEFAULT_NODE_ID;
    bool boot = cfg && stored && wait_bootup(PERSIST_DEFAULT_NODE_ID, 3000);
    report(15, "lss fastscan", boot, "found=%08lx:%08lx:%08lx:%08lx match=%d configured=%d stored=%d bootup=%d",
           (unsigned long)found[0], (unsigned long)found[1], (unsigned long)found[2], (unsigned long)found[3], match,
           cfg, stored, boot);
}

static void restart_in_stage(uint32_t stage)
{
    s_rtc.stage = stage;
    ESP_LOGI(TAG, "restarting for stage %lu", (unsigned long)stage);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

static void finish(void)
{
    if (s_rtc.failed == 0) {
        ESP_LOGI(TAG, "SELFTEST PASS");
    } else {
        ESP_LOGE(TAG, "SELFTEST FAIL (%lu steps failed)", (unsigned long)s_rtc.failed);
    }
    s_rtc.stage = 4;
}

static void selftest_task(void *arg)
{
    s_node_id = persist_get_node_id();
    ESP_LOGI(TAG, "SELFTEST stage %lu start: node-ID 0x%02x, %u kbit/s", (unsigned long)s_rtc.stage, s_node_id,
             persist_get_bitrate_kbit());

    switch (s_rtc.stage) {
    case 0:
        if (s_node_id != PERSIST_DEFAULT_NODE_ID || persist_get_bitrate_kbit() != PERSIST_DEFAULT_BITRATE_KBIT
            || persist_get_led_state() != 0) {
            /* left over from an interrupted run */
            ESP_LOGW(TAG, "NVS holds values of an earlier run, restoring the defaults first");
            persist_set_node_id(PERSIST_DEFAULT_NODE_ID);
            persist_set_bitrate_kbit(PERSIST_DEFAULT_BITRATE_KBIT);
            persist_set_led_state(0);
            restart_in_stage(0);
        }
        stage0_bus_steps();
        step_identity();
        step_led();
        step_lss_node_id();
        step_lss_bitrate();
        persist_set_node_id(0x11);
        persist_set_bitrate_kbit(250);
        restart_in_stage(1);
        break;

    case 1: {
        bool ok = s_node_id == 0x11 && persist_get_bitrate_kbit() == 250 && wait_bootup(0x11, 3000);
        report(6, "restart with node-ID 0x11 / 250 kbit/s", ok, "node-ID 0x%02x, %u kbit/s", s_node_id,
               persist_get_bitrate_kbit());
        step_led_restored();
        persist_set_node_id(0xFF);
        persist_set_bitrate_kbit(PERSIST_DEFAULT_BITRATE_KBIT);
        restart_in_stage(2);
        break;
    }

    case 2:
        step_unconfigured();
        step_fastscan();
        restart_in_stage(3);
        break;

    case 3: {
        bool ok = s_node_id == PERSIST_DEFAULT_NODE_ID && persist_get_bitrate_kbit() == PERSIST_DEFAULT_BITRATE_KBIT
                  && persist_get_led_state() == 0 && wait_bootup(PERSIST_DEFAULT_NODE_ID, 3000);
        report(7, "values restored", ok, "node-ID 0x%02x, %u kbit/s, led_state %u", s_node_id,
               persist_get_bitrate_kbit(), persist_get_led_state());
        finish();
        break;
    }
    }
    vTaskDelete(NULL);
}

void co_selftest_start(void)
{
    /* Only a software restart inside a run continues it; reset button, flashing and power-on start a new run. */
    if (esp_reset_reason() != ESP_RST_SW || s_rtc.magic != RTC_MAGIC || s_rtc.stage > 3) {
        s_rtc.stage = 0;
        s_rtc.failed = 0;
    }
    s_rtc.magic = RTC_MAGIC;

    s_queue = xQueueCreate(64, sizeof(frame_t));
    configASSERT(s_queue);
    if (s_rtc.stage == 0) {
        probe_bitrates();
    }
    co_port_set_rx_tap(tap);
    xTaskCreate(selftest_task, "selftest", 4096, NULL, 4, NULL);
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */