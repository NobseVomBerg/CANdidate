/*
 * FW part of the self test (self-test build only). The framework is components/co_port_esp32/co_selftest.c; the stages
 * and steps are listed in docs/milestones/M1-port-design.md (steps 1 to 15) and M3-bootloader-app.md (steps 16 to 25).
 *
 * Stages in the FW:
 *   0  node-ID 0x10, 500 kbit/s: bus steps (M1 and M2), ends with the LED state 1 stored and node-ID 0x11 / 250 kbit/s
 *   1  checks node-ID 0x11 / 250 kbit/s and the restored LED, ends with node-ID 0xFF (unconfigured)
 *   2  checks the silent unconfigured node, finds it by fastscan, gives it node-ID 0x10
 *   3  checks the final state, then the FW side of 0x1F51; 0x1F51 = 0 leads to the BL (stage 4)
 *   6  FW started by the BL; restart
 *   7  still the FW; 0x1F51 = 0 leads to the BL (stage 8)
 *  12  the FW that the BL received by SDO (M4, step 33); end of the run
 */

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_CAN_SELF_TEST

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_timer.h"

#include "board.h"
#include "co_app.h"
#include "OD.h"
#include "co_selftest.h"
#include "fwstate.h"
#include "persist.h"
#include "version.h"

#define FLOOD_ID 0x1F0
#define FLOOD_FRAMES 200

static const char *TAG = "selftest_fw";

static volatile bool s_writer_run;
static volatile uint32_t s_writer_count;

/* RPDO1 (default COB-ID 0x200 + node-ID) with one byte: 0x6200:01 */
static bool rpdo1_send(uint8_t value)
{
    return co_port_send_raw(0x200 + st_node_id(), &value, 1) == ESP_OK;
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
    bool boot = st_wait_bootup(st_node_id(), 3000);
    period = st_heartbeat_period_ms(3000);
    st_report(1, "bootup+heartbeat", boot && hb_od > 0 && st_near(period, hb_od),
              "boot=%d period=%d ms, 0x1017=%u ms", boot, period, hb_od);

    /* 2: SDO read 0x1000:00 and 0x1018:01..04 */
    uint32_t id[5] = {0};
    bool ok = st_sdo_read_u32(0x1000, 0, &id[0]) == 0;
    for (int sub = 1; sub <= 4; sub++) {
        ok = ok && st_sdo_read_u32(0x1018, sub, &id[sub]) == 0;
    }
    ok = ok && id[0] == 0x00020191 && id[2] == 0x43440001 && id[3] != 0 && id[3] == version_running()
         && id[4] == persist_get_serial();
    st_report(2, "sdo read identity", ok, "0x1000=0x%08lx vendor=0x%lx product=0x%lx rev=0x%08lx (%s) serial=0x%08lx",
              (unsigned long)id[0], (unsigned long)id[1], (unsigned long)id[2], (unsigned long)id[3],
              version_running_str(), (unsigned long)id[4]);

    /* 3: SDO write 0x1017 changes the heartbeat period, a missing object is aborted with 0x06020000 */
    bool wrote = st_sdo_write_u16(0x1017, 0, 500) == 0;
    period = st_heartbeat_period_ms(3000);
    abort_code = st_sdo_read_u32(0x5FFF, 0, &v);
    st_report(3, "sdo write+abort", wrote && st_near(period, 500) && abort_code == 0x06020000,
              "write=%d period=%d ms (want 500) abort=0x%08lx", wrote, period, (unsigned long)abort_code);

    /* 4: NMT reset communication gives a new boot-up message */
    bool sent = st_nmt_reset_communication();
    st_report(4, "nmt reset communication", sent && st_wait_bootup(st_node_id(), 3000), "%s", "");

    /* 5: 200 frames while NVS is written in a loop, all must arrive */
    CO_t *co = co_app_get();
    s_writer_count = 0;
    st_flood_start(FLOOD_ID);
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
    for (int i = 0; i < 200 && st_flood_count() < FLOOD_FRAMES; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_writer_run = false;
    vTaskDelay(pdMS_TO_TICKS(100));
    st_flood_stop();
    int missing = 0, dup = 0;
    for (int seq = 0; seq < FLOOD_FRAMES; seq++) {
        missing += st_flood_seen(seq) == 0;
        dup += st_flood_seen(seq) > 1;
    }
    bool rx_overflow = (co->CANmodule->CANerrorStatus & CO_CAN_ERRRX_OVERFLOW) != 0;
    st_report(5, "flood during nvs writes",
              send_errors == 0 && missing == 0 && dup == 0 && st_flood_count() == FLOOD_FRAMES && s_writer_count > 0
                  && !rx_overflow,
              "received=%lu/%d missing=%d dup=%d send_errors=%d nvs_writes=%lu rx_overflow=%d",
              (unsigned long)st_flood_count(), FLOOD_FRAMES, missing, dup, send_errors,
              (unsigned long)s_writer_count, rx_overflow);
}

/* 9: identity and device info objects match their sources */
static void step_identity(void)
{
    uint32_t v;
    char name[16], sw[16], hw[16];
    bool ok = st_sdo_read_u32(0x1000, 0, &v) == 0 && v == 0x00020191;

    ok = ok && st_sdo_read_u32(0x1018, 2, &v) == 0 && v == 0x43440001;
    ok = ok && st_sdo_read_string(0x1008, 0, name, sizeof(name)) == 12 && strcmp(name, "CANdidate FW") == 0;
    ok = ok && st_sdo_read_string(0x100A, 0, sw, sizeof(sw)) > 0 && strcmp(sw, version_running_str()) == 0;
    char want_hw[12];
    snprintf(want_hw, sizeof(want_hw), "%u", persist_get_hw_variant());
    ok = ok && st_sdo_read_string(0x1009, 0, hw, sizeof(hw)) > 0 && strcmp(hw, want_hw) == 0;
    ok = ok && st_sdo_read_u32(0x2000, 1, &v) == 0 && v == persist_get_hw_variant();
    ok = ok && st_sdo_read_u32(0x2000, 3, &v) == 0 && v == version_running();
    ok = ok && st_sdo_read_u32(0x2000, 4, &v) == 0 && v == 1;
    st_report(9, "identity objects", ok, "name=\"%s\" sw=\"%s\" hw=\"%s\"", name, sw, hw);
}

/* 10: LED by SDO and RPDO1, debounced persistence. Leaves LED state 1 stored. */
static void step_led(void)
{
    uint32_t v = 99;
    bool sdo_ok =
        st_sdo_write_u8(0x6200, 1, 1) == 0 && st_sdo_read_u32(0x6200, 1, &v) == 0 && v == 1 && board_led_get();
    bool rpdo0 = rpdo1_send(0);
    vTaskDelay(pdMS_TO_TICKS(100));
    bool rpdo0_ok = rpdo0 && st_sdo_read_u32(0x6200, 1, &v) == 0 && v == 0 && !board_led_get();
    bool rpdo1 = rpdo1_send(1);
    vTaskDelay(pdMS_TO_TICKS(100));
    bool rpdo1_ok = rpdo1 && st_sdo_read_u32(0x6200, 1, &v) == 0 && v == 1 && board_led_get();
    bool not_yet = persist_get_led_state() == 0; /* written 2 s after the last change, not before */
    vTaskDelay(pdMS_TO_TICKS(2500));
    bool stored = persist_get_led_state() == 1;
    st_report(10, "led sdo+rpdo+persist", sdo_ok && rpdo0_ok && rpdo1_ok && not_yet && stored,
              "sdo=%d rpdo0=%d rpdo1=%d not_stored_early=%d stored=%d", sdo_ok, rpdo0_ok, rpdo1_ok, not_yet, stored);
}

/* 11: LSS configure node-ID 0x12 + store + reset communication, then back to 0x10 the same way */
static void step_lss_node_id(void)
{
    st_frame_t f;
    int inquired = -1;
    uint8_t node_ids[2] = {0x12, PERSIST_DEFAULT_NODE_ID};
    bool ok = true, boot[2] = {false, false}, stored[2] = {false, false};

    for (int i = 0; i < 2; i++) {
        ok = ok && st_lss(0x04, 1, 0, NULL); /* switch state global: configuration */
        if (i == 0) {
            ok = ok && st_lss_inquire_node_id(&inquired) && inquired == st_node_id();
        }
        ok = ok && st_lss(0x11, node_ids[i], 0, &f) && f.data[1] == 0;
        ok = ok && st_lss(0x17, 0, 0, &f) && f.data[1] == 0;
        stored[i] = persist_get_node_id() == node_ids[i];
        st_lss(0x04, 0, 0, NULL); /* back to waiting; the active node-ID changes with the reset below */
        ok = ok && st_nmt_reset_communication();
        boot[i] = st_wait_bootup(node_ids[i], 3000);
        st_set_node_id(node_ids[i]);
        ok = ok && stored[i] && boot[i];
    }
    st_report(11, "lss node-id", ok, "inquired=0x%02x stored=%d/%d bootup=%d/%d", inquired, stored[0], stored[1],
              boot[0], boot[1]);
}

/* Switches the running node to the pending bitrate with "activate bit timing" and returns the time from the request
 * to the boot-up message in ms, or -1 */
static int lss_activate_bitrate(uint8_t table_index, uint16_t delay_ms, bool *accepted)
{
    st_frame_t f;
    uint8_t d[8] = {0x15, delay_ms & 0xFF, delay_ms >> 8};

    *accepted = st_lss(0x04, 1, 0, NULL) && st_lss(0x13, 0, table_index, &f) && f.data[1] == 0;
    if (!*accepted) {
        return -1;
    }
    st_queue_reset();
    int64_t start = esp_timer_get_time();
    if (co_port_send_raw(0x7E5, d, 8) != ESP_OK || !st_wait_frame(0x700 + st_node_id(), 1, 0, 3000, &f)) {
        return -1;
    }
    return (int)((f.t_us - start) / 1000);
}

/* 12: LSS bit timing: unsupported rate refused, 250 kbit/s activated (not stored), 500 kbit/s activated again */
static void step_lss_bitrate(void)
{
    st_frame_t f;
    bool refused = st_lss(0x04, 1, 0, NULL) && st_lss(0x13, 0, 9, &f) && f.data[1] == 0xFF && f.data[2] == 1;
    bool acc250, acc500;
    int ms250 = lss_activate_bitrate(3, 200, &acc250);
    uint16_t at250 = co_port_active_bitrate_kbit();
    bool not_stored = persist_get_bitrate_kbit() == PERSIST_DEFAULT_BITRATE_KBIT;
    int ms500 = lss_activate_bitrate(2, 100, &acc500);
    uint16_t at500 = co_port_active_bitrate_kbit();
    /* the switch delay is applied before and after the switch: at least twice the delay of the request */
    bool ok = refused && acc250 && at250 == 250 && not_stored && ms250 >= 360 && ms250 < 2000 && acc500
              && at500 == 500 && ms500 >= 180 && ms500 < 2000;
    st_report(12, "lss bit timing", ok,
              "refused=%d 250: ok=%d active=%u %d ms; stored=%u; 500: ok=%d active=%u %d ms", refused, acc250, at250,
              ms250, persist_get_bitrate_kbit(), acc500, at500, ms500);
}

/* 13 (stage 1): the LED state comes back after the restart; then it goes to 0 and is stored */
static void step_led_restored(void)
{
    uint32_t v = 99;
    bool restored = st_sdo_read_u32(0x6200, 1, &v) == 0 && v == 1 && board_led_get() && persist_get_led_state() == 1;
    bool cleared = st_sdo_write_u8(0x6200, 1, 0) == 0 && !board_led_get() && wait_stored_led(0, 2500);
    st_report(13, "led restored+cleared", restored && cleared, "restored=%d (0x6200:01=%lu) cleared=%d", restored,
              (unsigned long)v, cleared);
}

/* 14 (stage 2): the node with node-ID 0xFF sends no boot-up and answers LSS */
static void step_unconfigured(void)
{
    bool silent = !st_any_bootup(1500);
    int inquired = -1;
    bool lss_ok = st_lss(0x04, 1, 0, NULL) && st_lss_inquire_node_id(&inquired) && inquired == 0xFF;
    st_report(14, "unconfigured node", silent && lss_ok, "silent=%d inquired=0x%02x", silent, inquired);
}

/* One acknowledged fastscan request? */
static bool fastscan_ack(uint32_t id, uint8_t bit_check, uint8_t sub, uint8_t next)
{
    uint8_t d[8] = {0x51, id & 0xFF, (id >> 8) & 0xFF, (id >> 16) & 0xFF, id >> 24, bit_check, sub, next};
    st_frame_t f;

    st_queue_reset();
    return co_port_send_raw(0x7E5, d, 8) == ESP_OK && st_wait_frame(0x7E4, 1, 0x4F, 25, &f);
}

/* 15 (stage 2): fastscan finds the LSS address, then node-ID 0x10 is configured and stored; leaving the LSS state
 * resets the communication on its own */
static void step_fastscan(void)
{
    st_lss(0x04, 0, 0, NULL); /* fastscan needs the waiting state */
    const uint32_t want[4] = {0, 0x43440001, version_running(), persist_get_serial()};
    uint32_t found[4] = {0};
    st_frame_t f;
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
    bool cfg = match && st_lss_inquire_node_id(&inquired) && inquired == 0xFF
               && st_lss(0x11, PERSIST_DEFAULT_NODE_ID, 0, &f) && f.data[1] == 0 && st_lss(0x17, 0, 0, &f)
               && f.data[1] == 0;
    bool stored = persist_get_node_id() == PERSIST_DEFAULT_NODE_ID;
    st_queue_reset();
    st_lss(0x04, 0, 0, NULL);
    st_set_node_id(PERSIST_DEFAULT_NODE_ID);
    bool boot = cfg && stored && st_wait_bootup(PERSIST_DEFAULT_NODE_ID, 3000);
    st_report(15, "lss fastscan", boot, "found=%08lx:%08lx:%08lx:%08lx match=%d configured=%d stored=%d bootup=%d",
              (unsigned long)found[0], (unsigned long)found[1], (unsigned long)found[2], (unsigned long)found[3],
              match, cfg, stored, boot);
}

/* Writes 0x1F51 = 0 and leaves the stage to the BL. The FW restarts about 100 ms after the SDO answer. */
static void stop_to_bl(int step, uint32_t next_stage)
{
    st_set_stage(next_stage);
    uint32_t abort_code = st_sdo_write_u8(0x1F51, 1, 0);
    if (abort_code != 0) {
        st_report(step, "fw stop over 0x1F51", false, "write 0 failed: 0x%08lx", (unsigned long)abort_code);
        st_finish();
        return;
    }
    ESP_LOGI(TAG, "0x1F51 = 0 accepted, waiting for the restart");
    vTaskDelay(pdMS_TO_TICKS(3000));
    st_report(step, "fw stop over 0x1F51", false, "no restart");
    st_finish();
}

/* 16 (stage 3): the FW side of the program objects */
static void step_program_control(void)
{
    uint32_t control = 99, bl_version = 0, running = 0, crc = 99, v;
    bool ok = st_sdo_read_u32(0x1F51, 1, &control) == 0 && control == 1;
    ok = ok && st_sdo_read_u32(0x2000, 2, &bl_version) == 0 && bl_version != 0 && bl_version == fwstate_bl_version();
    ok = ok && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1;
    ok = ok && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == persist_get_fw_crc();
    bool clear_refused = st_sdo_write_u8(0x1F51, 1, 3) == 0x08000022;
    bool bad_refused = st_sdo_write_u8(0x1F51, 1, 7) == 0x06090030;
    bool not_in_fw = st_sdo_read_u32(0x1F57, 1, &v) == 0x06020000; /* 0x1F57 exists in the BL only */
    st_report(16, "fw program control", ok && clear_refused && bad_refused && not_in_fw,
              "0x1F51=%lu bl_version=0x%08lx running=%lu 0x1F56=0x%08lx clear_refused=%d bad_refused=%d no_1F57=%d",
              (unsigned long)control, (unsigned long)bl_version, (unsigned long)running, (unsigned long)crc,
              clear_refused, bad_refused, not_in_fw);
}

/* 19 / 20: the FW runs (stage 6 right after the start, stage 7 after one more restart) */
static void step_fw_runs(int n, const char *name)
{
    uint32_t control = 99, running = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool ok = boot && !fwstate_running_is_bl() && st_sdo_read_u32(0x1F51, 1, &control) == 0 && control == 1
              && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1;
    st_report(n, name, ok, "boot=%d 0x1F51=%lu running=%lu", boot, (unsigned long)control, (unsigned long)running);
}

/* 33 (stage 12): the FW that the BL received by SDO runs; its 0x1F56 is the CRC-32 of the image */
static void step_fw_after_download(void)
{
    st_source_t src;
    uint32_t control = 99, running = 0, crc = 99, fwv = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &src);
    uint32_t want_crc = source ? st_source_crc32(&src) : 0;
    bool ok = boot && !fwstate_running_is_bl() && st_sdo_read_u32(0x1F51, 1, &control) == 0 && control == 1
              && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1
              && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv == version_running()
              && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == want_crc && want_crc != 0
              && persist_get_fw_crc() == want_crc;
    st_report(33, "fw after download", ok, "boot=%d 0x1F51=%lu running=%lu 0x2000:03=0x%08lx 0x1F56=0x%08lx (want 0x%08lx)",
              boot, (unsigned long)control, (unsigned long)running, (unsigned long)fwv, (unsigned long)crc,
              (unsigned long)want_crc);
}

void selftest_app_run(uint32_t stage)
{
    switch (stage) {
    case 0:
        if (st_node_id() != PERSIST_DEFAULT_NODE_ID || persist_get_bitrate_kbit() != PERSIST_DEFAULT_BITRATE_KBIT
            || persist_get_led_state() != 0) {
            /* left over from an interrupted run */
            ESP_LOGW(TAG, "NVS holds values of an earlier run, restoring the defaults first");
            persist_set_node_id(PERSIST_DEFAULT_NODE_ID);
            persist_set_bitrate_kbit(PERSIST_DEFAULT_BITRATE_KBIT);
            persist_set_led_state(0);
            st_goto_stage(0);
        }
        stage0_bus_steps();
        step_identity();
        step_led();
        step_lss_node_id();
        step_lss_bitrate();
        persist_set_node_id(0x11);
        persist_set_bitrate_kbit(250);
        st_goto_stage(1);
        break;

    case 1: {
        bool ok = st_node_id() == 0x11 && persist_get_bitrate_kbit() == 250 && st_wait_bootup(0x11, 3000);
        st_report(6, "restart with node-ID 0x11 / 250 kbit/s", ok, "node-ID 0x%02x, %u kbit/s", st_node_id(),
                  persist_get_bitrate_kbit());
        step_led_restored();
        persist_set_node_id(0xFF);
        persist_set_bitrate_kbit(PERSIST_DEFAULT_BITRATE_KBIT);
        st_goto_stage(2);
        break;
    }

    case 2:
        step_unconfigured();
        step_fastscan();
        st_goto_stage(3);
        break;

    case 3: {
        bool ok = st_node_id() == PERSIST_DEFAULT_NODE_ID && persist_get_bitrate_kbit() == PERSIST_DEFAULT_BITRATE_KBIT
                  && persist_get_led_state() == 0 && st_wait_bootup(PERSIST_DEFAULT_NODE_ID, 3000);
        st_report(7, "values restored", ok, "node-ID 0x%02x, %u kbit/s, led_state %u", st_node_id(),
                  persist_get_bitrate_kbit(), persist_get_led_state());
        step_program_control();
        stop_to_bl(17, 4);
        break;
    }

    case 6:
        step_fw_runs(19, "fw started by the bl");
        st_goto_stage(7);
        break;

    case 7:
        step_fw_runs(20, "fw stays after restart");
        stop_to_bl(21, 8);
        break;

    case 12:
        step_fw_after_download();
        st_finish();
        break;

    default:
        st_report(25, "stage", false, "stage %lu does not run in the FW", (unsigned long)stage);
        st_finish();
        break;
    }
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
