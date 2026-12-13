/*
 * BL part of the self test (self-test build only). Framework: components/co_port_esp32/co_selftest.c, steps:
 * docs/milestones/M3-bootloader-app.md (17 to 24), M4-program-download.md (26 to 32, 43), M6-template.md (42) and
 * M9-wifi-ota.md part 1 (44, 47; two FW slots).
 *
 * Stages in the BL:
 *   0  a fresh run starts in the BL after a hard reset: select the FW and restart (the FW runs stages 0 to 3)
 *   4  BL after the stop over 0x1F51 in the FW (step 17), restart
 *   5  BL after that restart (step 18), then 0x1F51 = 1 starts the FW (stage 6)
 *   8  BL after the second stop (step 21), 0x1F51 = 1 starts the FW unconfirmed (stage 15 in the FW, step 41)
 *  16  BL after the rollback without a previous FW (step 42); block download into the other slot ota_1 (44), then
 *      0x1F51 = 1 starts it unconfirmed (stage 17 in the FW, step 45; the rollback to the FW in ota_0 is stage 18)
 *  19  BL after the stop in stage 18: corrupts the FW slot ota_0 and selects it (step 22), restart: the IDF bootloader
 *      falls back to the factory app
 *   9  BL after the fallback: rejected FW reported (step 23), 0x1F51 = 3 clears both slots (step 24); M4: downloads of
 *      a wrong image (26) and of the FW copy with a client abort (27), restart
 *  10  BL without FW (28); block download with a flipped bit (29), of the good image (30, into ota_1) and the same
 *      segmented (43, into ota_0); 0x1F51 = 2 (31)
 *  11  BL after the reset, FW valid (32); a download aborted by the client keeps it (47), then 0x1F51 = 1 starts it
 *      (stage 12 runs in the FW)
 */

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_CAN_SELF_TEST

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_partition.h"

#include "co_selftest.h"
#include "fwstate.h"
#include "persist.h"
#include "version.h"

#define CORRUPT_OFFSET 0x10000
#define CORRUPT_SIZE 0x1000

static const char *TAG = "selftest_bl";

/* 17 (stage 4): identity and program objects of the BL */
static void step_bl_identity(void)
{
    uint32_t v = 99, product = 0, devtype = 99, c1 = 99, st = 99, fwv = 0, running = 0, bl_v = 0, hw = 0;
    char name[16] = "", sw[16] = "";
    int inquired = -1;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool ok = boot && st_sdo_read_u32(0x1000, 0, &devtype) == 0 && devtype == 0;

    ok = ok && st_sdo_read_u32(0x1018, 2, &product) == 0 && product == 0x43440002;
    ok = ok && st_sdo_read_string(0x1008, 0, name, sizeof(name)) == 12 && strcmp(name, "CANdidate BL") == 0;
    ok = ok && st_sdo_read_string(0x100A, 0, sw, sizeof(sw)) > 0 && strcmp(sw, version_running_str()) == 0;
    ok = ok && st_sdo_read_u32(0x2000, 1, &hw) == 0;
    ok = ok && st_sdo_read_u32(0x2000, 2, &bl_v) == 0 && bl_v == version_running();
    ok = ok && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv != 0 && fwv == fwstate_fw_version();
    ok = ok && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 2;
    ok = ok && st_sdo_read_u32(0x1F51, 1, &c1) == 0 && c1 == 0;
    ok = ok && st_sdo_read_u32(0x1F57, 1, &st) == 0 && st == 0;
    bool dl_refused = st_sdo_write_u8(0x1F50, 1, 0) == 0x08000020;
    bool lss_ok = st_lss(0x04, 1, 0, NULL) && st_lss_inquire_node_id(&inquired) && inquired == st_node_id();
    st_lss(0x04, 0, 0, NULL);
    (void)v;
    st_report(17, "bl identity", ok && dl_refused && lss_ok, "boot=%d name=\"%s\" sw=\"%s\" fw=0x%08lx running=%lu "
              "1F51=%lu 1F57=%lu dl_refused=%d lss=0x%02x",
              boot, name, sw, (unsigned long)fwv, (unsigned long)running, (unsigned long)c1, (unsigned long)st,
              dl_refused, inquired);
}

/* 18 (stage 5): the BL stays in the BL after a restart */
static void step_bl_stays(void)
{
    uint32_t running = 0, c1 = 99;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool ok = boot && fwstate_running_is_bl() && !fwstate_fw_selected()
              && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 2 && st_sdo_read_u32(0x1F51, 1, &c1) == 0
              && c1 == 0;
    st_report(18, "bl stays after restart", ok, "boot=%d running=%lu 0x1F51=%lu", boot, (unsigned long)running,
              (unsigned long)c1);
}

/* 21 (stage 8): the BL after the second stop */
static void step_bl_after_stop(void)
{
    uint32_t running = 0, st = 99;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool ok = boot && fwstate_running_is_bl() && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 2
              && st_sdo_read_u32(0x1F57, 1, &st) == 0 && st == 0;
    st_report(21, "bl after fw stop", ok, "boot=%d running=%lu 0x1F57=%lu", boot, (unsigned long)running,
              (unsigned long)st);
}

/* 22 (stage 19, after step 46): the BL starts the previous FW, which took the FW slot ota_0 back (0x1F57 = 0), and
 * ota_1 still holds the rolled-back image of step 44. Select the FW (ota_1 becomes the rollback target), then overwrite
 * 4 kB of ota_0; the image check must fail now. It has to be ota_0: the IDF bootloader falls back from a broken ota_0
 * to factory, but from a broken ota_1 to a valid ota_0. */
static void step_corrupt(void)
{
    const esp_partition_t *fw = fwstate_slot_partition(0);
    static uint8_t junk[CORRUPT_SIZE];
    uint32_t st = 99;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool other_valid = fwstate_verify_slot(1) == ESP_OK;
    bool kept = boot && fwstate_fw_slot() == 0 && fwstate_verify_fw() == ESP_OK && other_valid
                && st_sdo_read_u32(0x1F57, 1, &st) == 0 && st == 0;
    esp_err_t sel = fwstate_select_fw();
    esp_err_t er = ESP_FAIL, wr = ESP_FAIL;

    memset(junk, 0xA5, sizeof(junk));
    if (fw != NULL) {
        er = esp_partition_erase_range(fw, CORRUPT_OFFSET, CORRUPT_SIZE);
        wr = er == ESP_OK ? esp_partition_write(fw, CORRUPT_OFFSET, junk, sizeof(junk)) : er;
    }
    esp_err_t ver = fwstate_verify_fw();
    bool selected = fwstate_fw_selected();
    st_report(22, "corrupt selected fw",
              kept && sel == ESP_OK && er == ESP_OK && wr == ESP_OK && ver != ESP_OK && selected,
              "boot=%d fw_slot=ota_%u 0x1F57=0x%02lx ota_1_valid=%d select=%d erase=%d write=%d verify=%d (must fail) "
              "otadata_selects_fw_slot=%d",
              boot, fwstate_fw_slot(), (unsigned long)st, other_valid, sel, er, wr, ver, selected);
}

/* Collects the boot-up and the emergency after a start; they come in either order */
static void wait_bootup_and_emcy(bool *got_boot, bool *got_emcy, uint32_t *emcy_code, uint32_t *emcy_reg,
                                 uint32_t *emcy_info)
{
    st_frame_t f;

    *got_boot = *got_emcy = false;
    *emcy_code = *emcy_reg = *emcy_info = 0;
    for (int i = 0; i < 6 && !(*got_boot && *got_emcy); i++) {
        if (!st_next_frame(3000, &f)) {
            break;
        }
        if (f.id == 0x700 + st_node_id() && f.dlc >= 1 && f.data[0] == 0) {
            *got_boot = true;
        } else if (f.id == 0x80 + st_node_id() && f.dlc == 8) {
            *got_emcy = true;
            *emcy_code = f.data[0] | (f.data[1] << 8);
            *emcy_reg = f.data[2];
            *emcy_info = f.data[4] | (f.data[5] << 8) | ((uint32_t)f.data[6] << 16) | ((uint32_t)f.data[7] << 24);
        }
    }
}

/* 42 (stage 16): the FW was not confirmed and the other slot holds no valid image: the IDF bootloader marked it aborted
 * and started the BL, which reports it like a rejected FW. The image in the FW slot itself is intact. */
static void step_rollback(void)
{
    bool got_boot, got_emcy;
    uint32_t emcy_code, emcy_reg, emcy_info, running = 0, st = 99;

    wait_bootup_and_emcy(&got_boot, &got_emcy, &emcy_code, &emcy_reg, &emcy_info);
    bool rolled_back = fwstate_fw_rolled_back();
    bool ok = got_boot && got_emcy && emcy_code == 0x6200 && (emcy_reg & 0x80) && emcy_info == 2 && rolled_back
              && fwstate_running_is_bl();
    ok = ok && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 2 && st_sdo_read_u32(0x1F57, 1, &st) == 0
         && st == 0x02;
    bool state_invalid = persist_get_fw_state() == FW_STATE_INVALID;
    bool start_refused = st_sdo_write_u8(0x1F51, 1, 1) == 0x08000022;
    uint8_t slot = fwstate_fw_slot();
    bool alone = fwstate_verify_fw() == ESP_OK && fwstate_verify_slot(slot == 0 ? 1 : 0) != ESP_OK;
    st_report(42, "rollback to bl", ok && state_invalid && start_refused && alone,
              "boot=%d emcy=%d code=0x%04lx reg=0x%02lx info=%lu running=%lu aborted=%d 0x1F57=0x%02lx fw_state=%u "
              "start_refused=%d ota_%u intact, other slot not valid=%d",
              got_boot, got_emcy, (unsigned long)emcy_code, (unsigned long)emcy_reg, (unsigned long)emcy_info,
              (unsigned long)running, rolled_back, (unsigned long)st, persist_get_fw_state(), start_refused, slot,
              alone);
}

/* 23 / 24 (stage 9): rejected FW after the fallback of the IDF bootloader, then clear: ota_1 still holds the image of
 * step 44, and the clear must empty both slots */
static void step_rejected_and_clear(void)
{
    bool got_boot, got_emcy;
    uint32_t emcy_code, emcy_reg, emcy_info;

    wait_bootup_and_emcy(&got_boot, &got_emcy, &emcy_code, &emcy_reg, &emcy_info);
    uint32_t st = 99;
    bool bl = fwstate_running_is_bl();
    bool selected = fwstate_fw_selected();
    bool ok = got_boot && got_emcy && emcy_code == 0x6200 && (emcy_reg & 0x80) && emcy_info == 2 && bl && selected;
    bool read_ok = st_sdo_read_u32(0x1F57, 1, &st) == 0;
    ok = ok && read_ok && st == 0x02;
    bool state_invalid = persist_get_fw_state() == FW_STATE_INVALID;
    bool start_refused = st_sdo_write_u8(0x1F51, 1, 1) == 0x08000022;
    st_report(23, "rejected fw after fallback", ok && state_invalid && start_refused,
              "boot=%d emcy=%d code=0x%04lx reg=0x%02lx info=%lu running_bl=%d otadata_fw_slot=%d 0x1F57=0x%02lx "
              "fw_state=%u start_refused=%d",
              got_boot, got_emcy, (unsigned long)emcy_code, (unsigned long)emcy_reg, (unsigned long)emcy_info, bl,
              selected, (unsigned long)st, persist_get_fw_state(), start_refused);

    bool had_other = fwstate_verify_slot(1) == ESP_OK && persist_get_fw_crc(1) != 0;
    uint32_t fwv = 99, st2 = 99, crc = 99;
    bool clear = st_sdo_write_u8(0x1F51, 1, 3) == 0;
    bool ok2 = clear && st_sdo_read_u32(0x1F57, 1, &st2) == 0 && st2 == 0x02 && persist_get_fw_state() == FW_STATE_NONE
               && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv == 0 && !fwstate_fw_selected();
    bool emptied = fwstate_verify_slot(0) != ESP_OK && fwstate_verify_slot(1) != ESP_OK && persist_get_fw_crc(0) == 0
                   && persist_get_fw_crc(1) == 0 && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == 0;
    st_report(24, "clear fw", ok2 && had_other && emptied,
              "clear=%d 0x1F57=0x%02lx fw_state=%u 0x2000:03=%lu otadata_fw_slot=%d ota_1 valid before=%d, both "
              "slots and CRCs empty=%d 0x1F56=%lu",
              clear, (unsigned long)st2, persist_get_fw_state(), (unsigned long)fwv, fwstate_fw_selected(), had_other,
              emptied, (unsigned long)crc);
}

/* Polls 0x1F57 until it has the wanted value: an abandoned download is noticed by the node within a few ms, or when
 * the SDO server times out (1 s). */
static bool wait_flash_status(uint32_t want, uint32_t timeout_ms, uint32_t *last)
{
    for (uint32_t waited = 0; waited <= timeout_ms; waited += 100) {
        *last = 99;
        if (st_sdo_read_u32(0x1F57, 1, last) == 0 && *last == want) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

/* 26 (stage 9): the BL's own image is no FW: refused at the header check, 0x1F57 = 0x06.
 * The server checks the header when the first chunk (SDO buffer, 900 bytes) is complete, so at most that much is sent. */
static void step_dl_wrong_image(void)
{
    const esp_partition_t *factory =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    st_download_t dl = {.block = false};
    st_download_result_t res = {0};
    uint32_t status = 99;
    bool source = factory != NULL && st_source_from_flash(factory->address, factory->size, &dl.src);

    if (source) {
        st_sdo_download(0x1F50, 1, &dl, &res);
    }
    bool read_ok = source && wait_flash_status(0x06, 1500, &status);
    st_report(26, "download wrong image", source && read_ok && res.abort_code == 0x08000020 && res.sent <= 900,
              "source=%d abort=0x%08lx sent=%lu 0x1F57=0x%02lx", source, source ? (unsigned long)res.abort_code : 0,
              source ? (unsigned long)res.sent : 0, (unsigned long)status);
}

/* 27 (stage 9): segmented download of the FW copy, the client aborts after 20 kB. It went into the slot that is not
 * the FW slot; the FW slot stays, and no slot holds a valid image (the sector of the abort is erased behind the last
 * byte written). */
static void step_dl_client_abort(void)
{
    st_download_t dl = {.block = false, .abort_after = 20 * 1024};
    st_download_result_t res = {0};
    uint32_t status = 99, fwv = 99;
    uint8_t slot = fwstate_fw_slot();
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &dl.src);

    if (source) {
        st_sdo_download(0x1F50, 1, &dl, &res);
    }
    bool flagged = source && wait_flash_status(0x02, 3000, &status);
    bool fwv_ok = st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv == 0;
    bool slots = fwstate_fw_slot() == slot && fwstate_verify_slot(0) != ESP_OK && fwstate_verify_slot(1) != ESP_OK;
    st_report(27, "download client abort",
              source && res.client_aborted && res.abort_code == 0 && res.sent >= dl.abort_after && flagged && fwv_ok
                  && persist_get_fw_state() == FW_STATE_NONE && !fwstate_fw_selected() && slots,
              "source=%lu bytes sent=%lu in %lu ms 0x1F57=0x%02lx 0x2000:03=%lu fw_slot=ota_%u kept, no valid slot=%d",
              source ? (unsigned long)dl.src.size : 0, source ? (unsigned long)res.sent : 0,
              source ? (unsigned long)(res.duration_us / 1000) : 0, (unsigned long)status, (unsigned long)fwv,
              fwstate_fw_slot(), slots);
}

/* 28 (stage 10): a restart after the aborted download comes back as BL without FW: no slot holds a valid image */
static void step_dl_restart_without_fw(void)
{
    uint32_t status = 99, fwv = 99, running = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool ok = boot && fwstate_running_is_bl() && !fwstate_fw_selected() && st_sdo_read_u32(0x1F57, 1, &status) == 0
              && status == 0x02 && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv == 0
              && st_sdo_read_u32(0x2000, 4, &running) == 0 && running == 2;
    bool start_refused = st_sdo_write_u8(0x1F51, 1, 1) == 0x08000022;
    bool no_fw = fwstate_verify_slot(0) != ESP_OK && fwstate_verify_slot(1) != ESP_OK;
    st_report(28, "bl without fw after abort", ok && start_refused && no_fw && persist_get_fw_state() == FW_STATE_NONE,
              "boot=%d 0x1F57=0x%02lx 0x2000:03=%lu running=%lu fw_state=%u start_refused=%d no valid slot=%d", boot,
              (unsigned long)status, (unsigned long)fwv, (unsigned long)running, persist_get_fw_state(),
              start_refused, no_fw);
}

/* 29 (stage 10): block download of the FW copy with a bit flipped at 50 %: refused at the end. It went into the slot
 * that is not the FW slot and is not valid there either; the FW slot stays. */
static void step_dl_flipped(void)
{
    st_download_t dl = {.block = true};
    st_download_result_t res = {0};
    uint32_t status = 99, crc = 99;
    uint8_t slot = fwstate_fw_slot();
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &dl.src);

    if (source) {
        dl.flip_at = dl.src.size / 2;
        st_sdo_download(0x1F50, 1, &dl, &res);
    }
    bool read_ok = st_sdo_read_u32(0x1F57, 1, &status) == 0 && st_sdo_read_u32(0x1F56, 1, &crc) == 0;
    bool start_refused = st_sdo_write_u8(0x1F51, 1, 1) == 0x08000022;
    bool slots = fwstate_fw_slot() == slot && fwstate_verify_slot(slot == 0 ? 1 : 0) != ESP_OK;
    st_report(29, "download flipped bit",
              source && res.abort_code == 0x08000020 && res.sent == dl.src.size && read_ok && status == 0x06 && crc == 0
                  && persist_get_fw_state() == FW_STATE_NONE && start_refused && !fwstate_fw_selected() && slots,
              "abort=0x%08lx sent=%lu/%lu 0x1F57=0x%02lx 0x1F56=%lu fw_state=%u start_refused=%d fw_slot=ota_%u "
              "kept, other slot not valid=%d",
              source ? (unsigned long)res.abort_code : 0, source ? (unsigned long)res.sent : 0,
              source ? (unsigned long)dl.src.size : 0, (unsigned long)status, (unsigned long)crc,
              persist_get_fw_state(), start_refused, fwstate_fw_slot(), slots);
}

/* 30 and 43 (stage 10), 44 (stage 16): download of the FW copy. It goes into the slot that is not the FW slot, which
 * becomes the FW slot once the image is stored and checked; the old FW slot keeps its image and CRC. Transfer time,
 * time to the answer of the last request (the BL checks the image before it answers) and heartbeat gap. */
static void dl_good(int n, const char *name, bool block)
{
    st_download_t dl = {.block = block};
    st_download_result_t res = {0};
    st_source_t written = {0};
    uint32_t status = 99, crc = 0, fwv = 0, hb = 0;
    uint8_t old_slot = fwstate_fw_slot();
    bool old_valid = fwstate_verify_slot(old_slot) == ESP_OK;
    uint32_t old_crc = persist_get_fw_crc(old_slot);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &dl.src);

    if (source) {
        st_sdo_download(0x1F50, 1, &dl, &res);
    }
    bool read_ok = st_sdo_read_u32(0x1F57, 1, &status) == 0 && st_sdo_read_u32(0x1F56, 1, &crc) == 0
                   && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && st_sdo_read_u32(0x1017, 0, &hb) == 0;
    bool done = source && res.abort_code == 0 && res.sent == dl.src.size;
    uint8_t slot = fwstate_fw_slot();
    const esp_partition_t *part = fwstate_slot_partition(slot);
    bool in_slot = slot != old_slot && part != NULL && st_source_from_flash(part->address, part->size, &written)
                   && written.size == res.sent && st_source_crc32(&written) == res.crc32;
    bool old_kept = (fwstate_verify_slot(old_slot) == ESP_OK) == old_valid && persist_get_fw_crc(old_slot) == old_crc;
    bool stored = read_ok && status == 0 && crc == res.crc32 && persist_get_fw_crc(slot) == res.crc32
                  && persist_get_fw_state() == FW_STATE_VALID && fwv != 0 && fwv == fwstate_fw_version()
                  && fwstate_verify_fw() == ESP_OK && !fwstate_fw_selected();
    bool gap_ok = hb > 0 && (uint32_t)res.max_heartbeat_gap_ms <= 2 * hb;
    unsigned long ms = (unsigned long)(res.duration_us / 1000);
    st_report(n, name, done && stored && in_slot && old_kept && gap_ok,
              "into ota_%u (was ota_%u, kept=%d), %lu bytes in %lu ms = %lu kB/s, answer to the last request after "
              "%d ms, max heartbeat gap %d ms (period %lu ms, %lu seen), crc 0x%08lx, fw 0x%08lx, abort=0x%lx "
              "0x1F57=0x%02lx",
              slot, old_slot, old_kept, (unsigned long)res.sent, ms, ms ? (unsigned long)res.sent / ms : 0,
              res.end_ms, res.max_heartbeat_gap_ms, (unsigned long)hb, (unsigned long)res.heartbeats,
              (unsigned long)res.crc32, (unsigned long)fwv, (unsigned long)res.abort_code, (unsigned long)status);
}

static void step_dl_good(void)
{
    dl_good(30, "download good image", true);
}

/* 43: the same image again, segmented with announced size, as CANopen Bench sends a download */
static void step_dl_good_segmented(void)
{
    dl_good(43, "download good image segmented", false);
}

/* 44 (stage 16): block download of the FW copy right after the rollback of step 42: it goes into ota_1, and the FW in
 * ota_0 (rolled back, but intact) stays as the rollback target of the next start */
static void step_dl_other_slot(void)
{
    dl_good(44, "download into the other slot", true);
}

/* 31 (stage 10): 0x1F51 = 2 restarts the BL, the FW stays valid (checked in stage 11) */
static void step_reset(void)
{
    st_set_stage(11);
    if (st_sdo_write_u8(0x1F51, 1, 2) != 0) {
        st_report(31, "bl reset", false, "0x1F51 = 2 refused");
        st_finish();
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(3000));
    st_report(31, "bl reset", false, "no restart");
    st_finish();
}

/* Writes 0x1F51 = 1 and leaves the stage to the FW: the BL restarts about 100 ms after the SDO answer. A refusal or a
 * missing restart is reported as step n. */
static void start_fw(int n, uint32_t next_stage)
{
    st_set_stage(next_stage);
    uint32_t abort_code = st_sdo_write_u8(0x1F51, 1, 1);
    if (abort_code != 0) {
        st_report(n, "start fw", false, "0x1F51 = 1 refused: 0x%08lx", (unsigned long)abort_code);
        st_finish();
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(3000));
    st_report(n, "start fw", false, "no restart");
    st_finish();
}

/* 32 (stage 11): BL after the reset, the FW is still valid; both slots hold an image (steps 30 and 43) */
static void step_after_reset(void)
{
    st_source_t src;
    uint32_t status = 99, crc = 99, fwv = 0, running = 0;
    bool boot = st_wait_bootup(st_node_id(), 3000);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &src);
    uint32_t want_crc = source ? st_source_crc32(&src) : 0;
    bool ok = boot && fwstate_running_is_bl() && !fwstate_fw_selected() && st_sdo_read_u32(0x1F57, 1, &status) == 0
              && status == 0 && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == want_crc && want_crc != 0
              && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv != 0 && st_sdo_read_u32(0x2000, 4, &running) == 0
              && running == 2 && persist_get_fw_state() == FW_STATE_VALID;
    bool both = fwstate_verify_slot(0) == ESP_OK && fwstate_verify_slot(1) == ESP_OK;
    st_report(32, "bl after reset, fw valid", ok && both,
              "boot=%d 0x1F57=0x%02lx 0x1F56=0x%08lx (want 0x%08lx) 0x2000:03=0x%08lx fw_state=%u fw_slot=ota_%u "
              "both slots valid=%d",
              boot, (unsigned long)status, (unsigned long)crc, (unsigned long)want_crc, (unsigned long)fwv,
              persist_get_fw_state(), fwstate_fw_slot(), both);
}

/* 47 (stage 11): segmented download of the FW copy, aborted by the client after 20 kB. It goes into the slot that is
 * not the FW slot (its image of step 30 is gone); the FW stays: 0x1F57 = 0x02, but FW slot, fw_state, 0x2000:03 and
 * 0x1F56 are unchanged, and 0x1F51 = 1 is accepted at once, without a restart. Step 33 checks in the FW (stage 12)
 * that this FW runs. */
static void step_dl_abort_keeps_fw(void)
{
    st_download_t dl = {.block = false, .abort_after = 20 * 1024};
    st_download_result_t res = {0};
    uint32_t status = 99, fwv = 0, crc = 99;
    uint8_t slot = fwstate_fw_slot();
    uint8_t other = slot == 0 ? 1 : 0;
    bool other_before = fwstate_verify_slot(other) == ESP_OK;
    uint32_t want_crc = persist_get_fw_crc(slot);
    bool source = st_source_from_flash(ST_SOURCE_FW_COPY, ST_SOURCE_AREA, &dl.src);

    if (source) {
        st_sdo_download(0x1F50, 1, &dl, &res);
    }
    bool aborted = source && res.client_aborted && res.abort_code == 0 && res.sent >= dl.abort_after
                   && wait_flash_status(0x02, 3000, &status);
    bool other_after = fwstate_verify_slot(other) == ESP_OK;
    bool kept = fwstate_fw_slot() == slot && fwstate_verify_fw() == ESP_OK && persist_get_fw_state() == FW_STATE_VALID
                && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv != 0 && fwv == fwstate_fw_version()
                && st_sdo_read_u32(0x1F56, 1, &crc) == 0 && crc == want_crc && want_crc != 0;
    st_report(47, "download aborted, fw kept", aborted && kept && other_before && !other_after,
              "sent=%lu 0x1F57=0x%02lx fw_slot=ota_%u 0x2000:03=0x%08lx 0x1F56=0x%08lx (want 0x%08lx), ota_%u valid "
              "before=%d after=%d",
              source ? (unsigned long)res.sent : 0, (unsigned long)status, slot, (unsigned long)fwv,
              (unsigned long)crc, (unsigned long)want_crc, other, other_before, other_after);
    start_fw(47, 12);
}

void selftest_app_run(uint32_t stage)
{
    switch (stage) {
    case 0:
        /* a fresh run: the FW has the stages 0 to 3 */
        ESP_LOGI(TAG, "fresh run in the BL: selecting the FW");
        if (fwstate_select_fw() != ESP_OK) {
            st_report(25, "select fw", false, "no valid FW in ota_%u", fwstate_fw_slot());
            st_finish();
            break;
        }
        st_goto_stage(0);
        break;

    case 4:
        step_bl_identity();
        st_goto_stage(5);
        break;

    case 5:
        step_bl_stays();
        start_fw(25, 6);
        break;

    case 8:
        step_bl_after_stop();
        start_fw(25, 15); /* unconfirmed: STAGE_PENDING in the FW */
        break;

    case 16:
        step_rollback();
        step_dl_other_slot();
        start_fw(25, 17); /* unconfirmed again: STAGE_PENDING_PREV in the FW */
        break;

    case 19:
        step_corrupt();
        st_goto_stage(9);
        break;

    case 9:
        step_rejected_and_clear();
        step_dl_wrong_image();
        step_dl_client_abort();
        st_goto_stage(10); /* otadata is erased by the clear (24) and the download (27) */
        break;

    case 10:
        step_dl_restart_without_fw();
        step_dl_flipped();
        step_dl_good();
        step_dl_good_segmented();
        step_reset();
        break;

    case 11:
        step_after_reset();
        step_dl_abort_keeps_fw();
        break;

    default:
        st_report(25, "stage", false, "stage %lu does not run in the BL", (unsigned long)stage);
        st_finish();
        break;
    }
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
