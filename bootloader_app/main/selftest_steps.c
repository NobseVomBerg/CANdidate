/*
 * BL part of the self test (self-test build only). Framework: components/co_port_esp32/co_selftest.c, steps:
 * docs/milestones/M3-bootloader-app.md (steps 17 to 24).
 *
 * Stages in the BL:
 *   0  a fresh run starts in the BL after a hard reset: select the FW and restart (the FW runs stages 0 to 3)
 *   4  BL after the stop over 0x1F51 in the FW (step 17), restart
 *   5  BL after that restart (step 18), then 0x1F51 = 1 starts the FW (stage 6)
 *   8  BL after the second stop (step 21), corrupts ota_0 and selects it (step 22), restart: the IDF bootloader falls
 *      back to the factory app
 *   9  BL after the fallback: rejected FW reported (step 23), 0x1F51 = 3 clears it (step 24)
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

/* 22 (stage 8): select ota_0, then overwrite 4 kB of it; the image check must fail now */
static void step_corrupt(void)
{
    const esp_partition_t *ota0 = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    static uint8_t junk[CORRUPT_SIZE];
    esp_err_t sel = fwstate_select_fw();
    esp_err_t er = ESP_FAIL, wr = ESP_FAIL;

    memset(junk, 0xA5, sizeof(junk));
    if (ota0 != NULL) {
        er = esp_partition_erase_range(ota0, CORRUPT_OFFSET, CORRUPT_SIZE);
        wr = er == ESP_OK ? esp_partition_write(ota0, CORRUPT_OFFSET, junk, sizeof(junk)) : er;
    }
    esp_err_t ver = fwstate_verify_fw();
    bool selected = fwstate_fw_selected();
    st_report(22, "corrupt selected fw", sel == ESP_OK && er == ESP_OK && wr == ESP_OK && ver != ESP_OK && selected,
              "select=%d erase=%d write=%d verify=%d (must fail) otadata_selects_ota_0=%d", sel, er, wr, ver, selected);
}

/* 23 / 24 (stage 9): rejected FW after the fallback of the IDF bootloader, then clear */
static void step_rejected_and_clear(void)
{
    st_frame_t f;
    bool got_boot = false, got_emcy = false;
    uint32_t emcy_code = 0, emcy_reg = 0, emcy_info = 0;

    /* the boot-up and the emergency come in either order */
    for (int i = 0; i < 6 && !(got_boot && got_emcy); i++) {
        if (!st_next_frame(3000, &f)) {
            break;
        }
        if (f.id == 0x700 + st_node_id() && f.dlc >= 1 && f.data[0] == 0) {
            got_boot = true;
        } else if (f.id == 0x80 + st_node_id() && f.dlc == 8) {
            got_emcy = true;
            emcy_code = f.data[0] | (f.data[1] << 8);
            emcy_reg = f.data[2];
            emcy_info = f.data[4] | (f.data[5] << 8) | ((uint32_t)f.data[6] << 16) | ((uint32_t)f.data[7] << 24);
        }
    }
    uint32_t st = 99;
    bool bl = fwstate_running_is_bl();
    bool selected = fwstate_fw_selected();
    bool ok = got_boot && got_emcy && emcy_code == 0x6200 && (emcy_reg & 0x80) && emcy_info == 2 && bl && selected;
    bool read_ok = st_sdo_read_u32(0x1F57, 1, &st) == 0;
    ok = ok && read_ok && st == 0x02;
    bool state_invalid = persist_get_fw_state() == FW_STATE_INVALID;
    bool start_refused = st_sdo_write_u8(0x1F51, 1, 1) == 0x08000022;
    st_report(23, "rejected fw after fallback", ok && state_invalid && start_refused,
              "boot=%d emcy=%d code=0x%04lx reg=0x%02lx info=%lu running_bl=%d otadata_ota_0=%d 0x1F57=0x%02lx "
              "fw_state=%u start_refused=%d",
              got_boot, got_emcy, (unsigned long)emcy_code, (unsigned long)emcy_reg, (unsigned long)emcy_info, bl,
              selected, (unsigned long)st, persist_get_fw_state(), start_refused);

    uint32_t fwv = 99, st2 = 99;
    bool clear = st_sdo_write_u8(0x1F51, 1, 3) == 0;
    bool ok2 = clear && st_sdo_read_u32(0x1F57, 1, &st2) == 0 && st2 == 0x02 && persist_get_fw_state() == FW_STATE_NONE
               && st_sdo_read_u32(0x2000, 3, &fwv) == 0 && fwv == 0 && !fwstate_fw_selected();
    st_report(24, "clear fw", ok2, "clear=%d 0x1F57=0x%02lx fw_state=%u 0x2000:03=%lu otadata_ota_0=%d", clear,
              (unsigned long)st2, persist_get_fw_state(), (unsigned long)fwv, fwstate_fw_selected());
}

void selftest_app_run(uint32_t stage)
{
    switch (stage) {
    case 0:
        /* a fresh run: the FW has the stages 0 to 3 */
        ESP_LOGI(TAG, "fresh run in the BL: selecting the FW");
        if (fwstate_select_fw() != ESP_OK) {
            st_report(25, "select fw", false, "no valid FW in ota_0");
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
        st_set_stage(6);
        if (st_sdo_write_u8(0x1F51, 1, 1) != 0) {
            st_report(25, "start fw", false, "0x1F51 = 1 refused");
            st_finish();
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(3000));
        st_report(25, "start fw", false, "no restart");
        st_finish();
        break;

    case 8:
        step_bl_after_stop();
        step_corrupt();
        st_goto_stage(9);
        break;

    case 9:
        step_rejected_and_clear();
        st_finish();
        break;

    default:
        st_report(25, "stage", false, "stage %lu does not run in the BL", (unsigned long)stage);
        st_finish();
        break;
    }
}

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
