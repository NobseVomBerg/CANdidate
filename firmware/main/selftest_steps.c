/*
 * FW part of the self test (self-test build only). The framework is components/co_port_esp32/co_selftest.c; the stages
 * and steps are listed in docs/milestones/M1-port-design.md (steps 1 to 15), M3-bootloader-app.md (steps 16 to 25),
 * M4-program-download.md (33), M6-template.md (34 to 41) and M9-wifi-ota.md part 1 (45, 46: two FW slots).
 *
 * Stages in the FW:
 *   0  node-ID 0x10, 500 kbit/s: bus steps (M1 and M2), ends with the LED state 1 stored and node-ID 0x11 / 250 kbit/s
 *   1  checks node-ID 0x11 / 250 kbit/s and the restored LED, ends with node-ID 0xFF (unconfigured)
 *   2  checks the silent unconfigured node, finds it by fastscan, gives it node-ID 0x10
 *   3  checks the final state, then the FW side of 0x1F51; 0x1F51 = 0 leads to the BL (stage 4)
 *   6  FW started by the BL; restart
 *   7  still the FW; 0x1F51 = 0 leads to the BL (stage 8)
 *  12  the FW that the BL received by SDO (M4, step 33), then M6 steps 34 to 38 (fault injection, save)
 *  13  step 39: saved parameters are back, "load" (restore defaults)
 *  14  step 40: defaults restored; end of the run
 *  15  step 41: FW started by the BL with the confirmation skipped (M6 block D), no valid image in the other slot:
 *      image pending; it restarts by itself and the IDF bootloader starts the BL (stage 16)
 *  17  step 45: the FW of step 44 in ota_1, started with the confirmation skipped; the FW in ota_0 is the rollback
 *      target; it restarts by itself
 *  18  step 46: the IDF bootloader rolled back to the FW in ota_0, which took the FW slot back and reported it;
 *      0x1F51 = 0 leads to the BL (stage 19)
 */

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_CAN_SELF_TEST

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "board.h"
#include "co_app.h"
#include "OD.h"
#include "co_selftest.h"
#include "fwstate.h"
#include "modules.h"
#include "persist.h"
#include "version.h"

#define FLOOD_ID 0x1F0
#define FLOOD_FRAMES 200

static const char *TAG = "selftest_fw";

#define STAGE_PENDING 15      /* step 41: no valid image in the other slot, the rollback ends in the BL */
#define STAGE_PENDING_PREV 17 /* step 45: the previous FW in the other slot is the rollback target */

/* Called from main.c before the self-test task has run: the stage comes from NVS. Only after a software restart (the
 * start by the BL), so that a stage left over by a hard reset cannot keep the FW unconfirmed. */
bool selftest_skip_confirm(void)
{
    uint32_t stage = 0, failed = 0;

    persist_get_selftest(&stage, &failed);
    return (stage == STAGE_PENDING || stage == STAGE_PENDING_PREV) && esp_reset_reason() == ESP_RST_SW;
}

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
    ok = ok && st_sdo_read_u32(0x2000, 5, &v) == 0 && v == modules_mask();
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
    ok = ok && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == persist_get_fw_crc((uint8_t)fwstate_running_slot());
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

/* 19 only: the image that the BL started has confirmed itself (on_running in main.c) */
static void step_fw_started_by_bl(void)
{
    uint32_t control = 99, running = 0;
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool ok = boot && !fwstate_running_is_bl() && st_sdo_read_u32(0x1F51, 1, &control) == 0 && control == 1
              && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1;
    bool got_state = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK;
    bool confirmed = !fwstate_fw_pending() && got_state && state == ESP_OTA_IMG_VALID;
    st_report(19, "fw started by the bl", ok && confirmed, "boot=%d 0x1F51=%lu running=%lu confirmed=%d (state %d)", boot,
              (unsigned long)control, (unsigned long)running, confirmed, (int)state);
}

/* 41 (stage 15): the FW started by the BL with the confirmation switched off: the image is pending, and the other slot
 * holds no valid image, so the rollback ends in the BL (step 42) */
static void step_fw_pending(void)
{
    uint32_t running = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool pending = fwstate_fw_pending();
    int slot = fwstate_running_slot();
    bool alone = slot >= 0 && (uint8_t)slot == fwstate_fw_slot() && fwstate_verify_slot(slot == 0 ? 1 : 0) != ESP_OK;
    bool ok = boot && !fwstate_running_is_bl() && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1;
    st_report(41, "fw pending, not confirmed", ok && pending && alone,
              "boot=%d running=%lu pending=%d ota_%d is the FW slot, other slot not valid=%d", boot,
              (unsigned long)running, pending, slot, alone);
}

/* 45 (stage 17): the FW downloaded into the other slot (step 44), started by the BL with the confirmation switched off:
 * it runs from the FW slot, is pending and serves the CRC of its own slot in 0x1F56; the previous FW in the other slot
 * is the rollback target (image valid, otadata state new) */
static void step_new_fw_pending(void)
{
    st_source_t src;
    uint32_t running = 0, crc = 99;
    esp_ota_img_states_t prev_state = ESP_OTA_IMG_UNDEFINED;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &src);
    uint32_t want_crc = source ? st_source_crc32(&src) : 0;
    int slot = fwstate_running_slot();
    uint8_t prev = slot == 0 ? 1 : 0;
    bool pending = fwstate_fw_pending();
    bool target = esp_ota_get_state_partition(fwstate_slot_partition(prev), &prev_state) == ESP_OK
                  && prev_state == ESP_OTA_IMG_NEW && fwstate_verify_slot(prev) == ESP_OK;
    bool ok = boot && slot >= 0 && (uint8_t)slot == fwstate_fw_slot() && st_sdo_read_u32(0x2000, 4, &running) == 0
              && running == 1 && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == want_crc && want_crc != 0
              && persist_get_fw_crc((uint8_t)slot) == want_crc;
    st_report(45, "new fw pending, previous fw kept", ok && pending && target,
              "boot=%d ota_%d fw_slot=ota_%u running=%lu pending=%d 0x1F56=0x%08lx (want 0x%08lx) ota_%u state %d, "
              "rollback target=%d",
              boot, slot, fwstate_fw_slot(), (unsigned long)running, pending, (unsigned long)crc,
              (unsigned long)want_crc, prev, (int)prev_state, target);
}

/* Collects the boot-up and the two emergencies of the rollback report: the report (error code not 0) and its reset
 * (error code 0), which follows it. The boot-up can come before or after them. */
static void wait_rollback_frames(bool *got_boot, st_frame_t *report, st_frame_t *reset)
{
    st_frame_t f;

    *got_boot = false;
    memset(report, 0, sizeof(*report));
    memset(reset, 0, sizeof(*reset));
    for (int i = 0; i < 10 && !(*got_boot && reset->dlc == 8); i++) {
        if (!st_next_frame(3000, &f)) {
            break;
        }
        bool emcy = f.id == 0x80 + st_node_id() && f.dlc == 8;
        if (f.id == 0x700 + st_node_id() && f.dlc >= 1 && f.data[0] == 0) {
            *got_boot = true;
        } else if (emcy && report->dlc == 0 && (f.data[0] != 0 || f.data[1] != 0)) {
            *report = f;
        } else if (emcy && report->dlc == 8 && reset->dlc == 0 && f.data[0] == 0 && f.data[1] == 0) {
            *reset = f;
        }
    }
}

/* 46 (stage 18): the new FW did not confirm itself; the IDF bootloader marked it aborted and started the previous FW.
 * That FW confirmed itself, made its own slot the FW slot again and reported the rollback once: EMCY 0x6200 with error
 * bit 0x41 in byte 3 and the CRC of the rolled-back image, reset at once (EMCY 0x0000, 0x1001 bit 7 clear). The error
 * register byte of both frames is only logged: report and reset are queued before the stack sends either, and it fills
 * in the register when it sends (0x00 then). 0x1F56 is the CRC of the FW's own slot. */
static void step_rollback_to_previous(void)
{
    bool got_boot;
    st_frame_t rep, rst;
    st_source_t src;
    uint32_t running = 0, crc = 99, reg = 0xFF;
    esp_ota_img_states_t rolled_state = ESP_OTA_IMG_UNDEFINED, own_state = ESP_OTA_IMG_UNDEFINED;

    wait_rollback_frames(&got_boot, &rep, &rst);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &src);
    uint32_t want_crc = source ? st_source_crc32(&src) : 0;
    unsigned rep_code = rep.data[0] | (rep.data[1] << 8);
    unsigned rst_code = rst.data[0] | (rst.data[1] << 8);
    uint32_t rep_info = rep.data[4] | (rep.data[5] << 8) | ((uint32_t)rep.data[6] << 16) | ((uint32_t)rep.data[7] << 24);
    uint32_t rst_info = rst.data[4] | (rst.data[5] << 8) | ((uint32_t)rst.data[6] << 16) | ((uint32_t)rst.data[7] << 24);
    bool emcy = rep.dlc == 8 && rep_code == 0x6200 && rep.data[3] == 0x41 && rep_info == want_crc && want_crc != 0
                && rst.dlc == 8 && rst.data[3] == 0x41 && rst_info == want_crc;
    int slot = fwstate_running_slot();
    uint8_t rolled = slot == 0 ? 1 : 0; /* the slot of the image that was rolled back */
    bool slots = slot >= 0 && (uint8_t)slot == fwstate_fw_slot()
                 && esp_ota_get_state_partition(fwstate_slot_partition(rolled), &rolled_state) == ESP_OK
                 && rolled_state == ESP_OTA_IMG_ABORTED && persist_get_fw_crc(rolled) == want_crc;
    bool confirmed = esp_ota_get_state_partition(esp_ota_get_running_partition(), &own_state) == ESP_OK
                     && own_state == ESP_OTA_IMG_VALID && !fwstate_fw_pending();
    bool ok = got_boot && slot >= 0 && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1
              && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == persist_get_fw_crc((uint8_t)slot)
              && st_sdo_read_u32(0x1001, 0, &reg) == 0 && (reg & 0x80) == 0;
    st_report(46, "rollback to the previous fw", ok && emcy && slots && confirmed,
              "boot=%d emcy 0x%04x reg 0x%02x bit 0x%02x info 0x%08lx, then 0x%04x bit 0x%02x info 0x%08lx (want "
              "0x%08lx); ota_%d fw_slot=ota_%u ota_%u state %d, own state %d; 0x1F56=0x%08lx 0x1001=0x%02lx",
              got_boot, rep_code, (unsigned)rep.data[2], (unsigned)rep.data[3], (unsigned long)rep_info, rst_code,
              (unsigned)rst.data[3], (unsigned long)rst_info, (unsigned long)want_crc, slot, fwstate_fw_slot(), rolled,
              (int)rolled_state, (int)own_state, (unsigned long)crc, (unsigned long)reg);
}

/* 33 (stage 12): the FW that the BL received by SDO runs, from the FW slot (the download aborted in step 47 did not
 * touch it); its 0x1F56 is the CRC-32 of the image */
static void step_fw_after_download(void)
{
    st_source_t src;
    uint32_t control = 99, running = 0, crc = 99, fwv = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &src);
    uint32_t want_crc = source ? st_source_crc32(&src) : 0;
    int slot = fwstate_running_slot();
    bool ok = boot && !fwstate_running_is_bl() && st_sdo_read_u32(0x1F51, 1, &control) == 0 && control == 1
              && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 1
              && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv == version_running()
              && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == want_crc && want_crc != 0
              && slot >= 0 && (uint8_t)slot == persist_get_fw_slot() && persist_get_fw_crc((uint8_t)slot) == want_crc;
    st_report(33, "fw after download", ok,
              "boot=%d 0x1F51=%lu running=%lu ota_%d fw_slot=ota_%u 0x2000:03=0x%08lx 0x1F56=0x%08lx (want 0x%08lx)",
              boot, (unsigned long)control, (unsigned long)running, slot, persist_get_fw_slot(), (unsigned long)fwv,
              (unsigned long)crc, (unsigned long)want_crc);
}

/* 34: emergency by fault injection 0x2100:01 */
static void step_fault_emergency(void)
{
    uint8_t node = st_node_id();
    st_frame_t f = {0};
    uint32_t reg = 0, hist = 0, reg2 = 0xFF;
    bool wr = st_sdo_write_u16(0x2100, 1, 0xFF10) == 0;
    bool emcy = wr && st_wait_frame(0x080 + node, 3, -1, 1000, &f);
    bool frame_ok = emcy && f.data[0] == 0x10 && f.data[1] == 0xFF && (f.data[2] & 0x80);
    bool read_ok = st_sdo_read_u32(0x1001, 0, &reg) == 0 && (reg & 0x80) && st_sdo_read_u32(0x1003, 1, &hist) == 0
                   && (hist & 0xFFFF) == 0xFF10;
    bool wr0 = st_sdo_write_u16(0x2100, 1, 0) == 0;
    bool emcy0 = wr0 && st_wait_frame(0x080 + node, 3, -1, 1000, &f);
    bool clear_ok = emcy0 && f.data[0] == 0 && f.data[1] == 0 && st_sdo_read_u32(0x1001, 0, &reg2) == 0 && !(reg2 & 0x80);
    st_report(34, "fault: emergency", frame_ok && read_ok && clear_ok,
              "emcy=%d frame_ok=%d 0x1001=0x%02lx 0x1003:01=0x%08lx cleared: emcy=%d 0x1001=0x%02lx", emcy, frame_ok,
              (unsigned long)reg, (unsigned long)hist, emcy0, (unsigned long)reg2);
}

/* 35: heartbeat pause 0x2100:02 */
static void step_fault_heartbeat_pause(void)
{
    st_frame_t f = {0};
    bool wr = st_sdo_write_u16(0x2100, 2, 2500) == 0;
    int64_t t0 = esp_timer_get_time();
    bool hb = wr && st_wait_frame(0x700 + st_node_id(), 1, -1, 5000, &f);
    int first_ms = hb ? (int)((f.t_us - t0) / 1000) : -1;
    int period = st_heartbeat_period_ms(3000);
    st_report(35, "fault: heartbeat pause", wr && hb && st_near(first_ms, 2500) && st_near(period, 1000),
              "first heartbeat after %d ms (want 2500), then period %d ms", first_ms, period);
}

static int timed_sdo_read(uint32_t *v, uint32_t *abort_code)
{
    int64_t t0 = esp_timer_get_time();
    *abort_code = st_sdo_read_u32(0x1000, 0, v);
    return (int)((esp_timer_get_time() - t0) / 1000);
}

/* 36: SDO delay 0x2100:03 */
static void step_fault_sdo_delay(void)
{
    uint32_t v, ac;
    int base = timed_sdo_read(&v, &ac);
    bool base_ok = ac == 0 && base < 100;
    uint32_t refused = st_sdo_write_u16(0x2100, 3, 10001);
    bool set = st_sdo_write_u16(0x2100, 3, 200) == 0;
    int slow = timed_sdo_read(&v, &ac);
    bool slow_ok = set && ac == 0 && slow >= 200 && slow <= 400;
    bool off = st_sdo_write_u16(0x2100, 3, 0) == 0;
    int fast = timed_sdo_read(&v, &ac);
    bool fast_ok = off && ac == 0 && fast < 100;
    st_report(36, "fault: sdo delay", base_ok && refused == 0x06090031 && slow_ok && fast_ok,
              "normal %d ms, 10001 refused=0x%08lx, delayed %d ms (want 200..400), off %d ms", base,
              (unsigned long)refused, slow, fast);
}

/* 37: bus-off 0x2100:04. The test sends nothing while it waits. */
static void step_fault_bus_off(void)
{
    uint8_t node = st_node_id();
    bool wr = st_sdo_write_u8(0x2100, 4, 1) == 0;
    int64_t t0 = esp_timer_get_time();
    int64_t deadline = t0 + 5000000;
    bool emcy = false, hb = false;
    int emcy_ms = -1, state = -1;
    st_frame_t f;

    while (wr && !hb) {
        int64_t left_ms = (deadline - esp_timer_get_time()) / 1000;
        if (left_ms <= 0 || !st_next_frame((uint32_t)left_ms, &f)) {
            break;
        }
        if (!emcy && f.id == 0x080 + node && f.dlc >= 2 && f.data[0] == 0x40 && f.data[1] == 0x81) {
            emcy = true;
            emcy_ms = (int)((f.t_us - t0) / 1000);
        } else if (emcy && f.id == 0x700 + node && f.dlc >= 1) {
            hb = true;
            state = f.data[0];
        }
    }
    uint32_t v = 0;
    uint32_t ac = wr ? st_sdo_read_u32(0x1000, 0, &v) : 1;

    /* A node that sends nothing gets no bus-off: the driver must reconnect RX after 2 s, or the node stays deaf. */
    bool hb_off = st_sdo_write_u16(0x1017, 0, 0) == 0;
    bool wr2 = st_sdo_write_u8(0x2100, 4, 1) == 0;
    int64_t quiet_end = esp_timer_get_time() + 2600000;
    bool emcy2 = false;
    int frames = 0;

    for (;;) {
        int64_t left_ms = (quiet_end - esp_timer_get_time()) / 1000;
        if (left_ms <= 0 || !st_next_frame((uint32_t)left_ms, &f)) {
            break;
        }
        frames++;
        if (f.id == 0x080 + node && f.dlc >= 2 && f.data[0] == 0x40 && f.data[1] == 0x81) {
            emcy2 = true;
        }
    }
    uint32_t ac2 = st_sdo_read_u32(0x1000, 0, &v);
    bool hb_on = st_sdo_write_u16(0x1017, 0, 1000) == 0;

    st_report(37, "fault: bus-off", wr && emcy && hb && ac == 0 && hb_off && wr2 && !emcy2 && ac2 == 0 && hb_on,
              "emcy 0x8140 after %d ms, heartbeat after it: state 0x%02x, sdo read afterwards=0x%lx; without a "
              "frame from the node: bus-off=%d frames=%d sdo read after 2.6 s=0x%lx",
              emcy_ms, state, (unsigned long)ac, emcy2, frames, (unsigned long)ac2);
}

/* 38: save the parameters (0x1010), then restart */
static void step_store_parameters(void)
{
    uint32_t bad = st_sdo_write_u32(0x1010, 1, 0x12345678);
    bool hb = st_sdo_write_u16(0x1017, 0, 400) == 0;
    bool led = st_sdo_write_u8(0x6200, 1, 1) == 0 && wait_stored_led(1, 5000);
    uint32_t save = st_sdo_write_u32(0x1010, 1, 0x65766173);
    st_report(38, "store parameters", bad == 0x08000020 && hb && led && save == 0,
              "wrong signature=0x%08lx 0x1017=400:%d led stored:%d save=0x%lx", (unsigned long)bad, hb, led,
              (unsigned long)save);
}

/* 39 (stage 13): the saved parameters are back, then "load" erases them */
static void step_stored_parameters(void)
{
    uint32_t hb_time = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    int period = boot ? st_heartbeat_period_ms(3000) : -1;
    bool ok = boot && st_near(period, 400) && st_sdo_read_u32(0x1017, 0, &hb_time) == 0 && hb_time == 400
              && persist_get_led_state() == 1;
    uint8_t led = persist_get_led_state();
    uint32_t load = st_sdo_write_u32(0x1011, 1, 0x64616F6C);
    st_report(39, "stored parameters", ok && load == 0, "boot=%d heartbeat period %d ms 0x1017=%lu led_state=%u load=0x%lx",
              boot, period, (unsigned long)hb_time, led, (unsigned long)load);
}

/* 40 (stage 14): the defaults are back */
static void step_defaults_restored(void)
{
    uint32_t hb_time = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    int period = boot ? st_heartbeat_period_ms(3000) : -1;
    bool ok = boot && st_near(period, 1000) && st_sdo_read_u32(0x1017, 0, &hb_time) == 0 && hb_time == 1000
              && persist_get_led_state() == 0 && st_node_id() == PERSIST_DEFAULT_NODE_ID
              && persist_get_node_id() == PERSIST_DEFAULT_NODE_ID;
    st_report(40, "defaults restored", ok, "boot=%d heartbeat period %d ms 0x1017=%lu led_state=%u node-ID 0x%02x", boot,
              period, (unsigned long)hb_time, persist_get_led_state(), st_node_id());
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
        step_fw_started_by_bl();
        st_goto_stage(7);
        break;

    case 7:
        step_fw_runs(20, "fw stays after restart");
        stop_to_bl(21, 8);
        break;

    case 12:
        step_fw_after_download();
        step_fault_emergency();
        step_fault_heartbeat_pause();
        step_fault_sdo_delay();
        step_fault_bus_off();
        step_store_parameters();
        st_goto_stage(13);
        break;

    case 13:
        step_stored_parameters();
        st_goto_stage(14);
        break;

    case 14:
        step_defaults_restored();
        st_finish();
        break;

    case STAGE_PENDING:
        step_fw_pending();
        /* no restart from here: the FW must restart by itself when the confirmation timeout passes (main.c) */
        st_set_stage(16);
        vTaskDelay(pdMS_TO_TICKS(15000));
        st_report(41, "fw pending, not confirmed", false, "no restart after the confirmation timeout");
        st_finish();
        break;

    case STAGE_PENDING_PREV:
        step_new_fw_pending();
        /* the same; the IDF bootloader then rolls back to the previous FW, which runs stage 18 */
        st_set_stage(18);
        vTaskDelay(pdMS_TO_TICKS(15000));
        st_report(45, "new fw pending, previous fw kept", false, "no restart after the confirmation timeout");
        st_finish();
        break;

    case 18:
        step_rollback_to_previous();
        stop_to_bl(22, 19);
        break;

    default:
        st_report(25, "stage", false, "stage %lu does not run in the FW", (unsigned long)stage);
        st_finish();
        break;
    }
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
