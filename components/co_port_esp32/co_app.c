/*
 * CANopenNode application glue: tasks and the communication-reset sequence (docs/milestones/M1-port-design.md).
 * Structure follows CANopenNode example/main_blank.c.
 */

#include "co_app.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "OD.h"
#include "persist.h"
#include "version.h"

#define MAINLINE_PRIO 5
#define REALTIME_PRIO 6
#define MAINLINE_STACK 4096
#define REALTIME_STACK 3072

/* Values for CO_CANopenInit(), as in main_blank.c */
#define NMT_CONTROL                                                                                                    \
    (CO_NMT_STARTUP_TO_OPERATIONAL | CO_NMT_ERR_ON_ERR_REG | CO_ERR_REG_GENERIC_ERR | CO_ERR_REG_COMMUNICATION)
#define FIRST_HB_TIME_MS 500
#define SDO_SRV_TIMEOUT_MS 1000
#define SDO_CLI_TIMEOUT_MS 500

/* The example OD has producer heartbeat 0; until the real OD exists (M2) the node starts with this. */
#define DEFAULT_HEARTBEAT_MS 1000

static const char *TAG = "co_app";

static CO_t *s_co;
static co_app_config_t s_cfg;

CO_t *co_app_get(void)
{
    return s_co;
}

/* One communication reset: everything from CO_CANinit to normal mode. Returns false on a fatal error. */
static bool comm_reset(void)
{
    uint8_t pending_node_id = persist_get_node_id();
    uint16_t pending_bitrate = persist_get_bitrate_kbit();
    uint32_t err_info = 0;
    CO_ReturnError_t err;

    OD_set_u32(OD_ENTRY_H1018_identity, 3, version_running(), true);
    OD_set_u32(OD_ENTRY_H1018_identity, 4, persist_get_serial(), true);

    err = CO_CANinit(s_co, NULL, pending_bitrate);
    if (err != CO_ERROR_NO) {
        ESP_LOGE(TAG, "CO_CANinit(%u kbit/s) failed: %d", pending_bitrate, err);
        return false;
    }

    CO_LSS_address_t lss_address = {.identity = {.vendorID = OD_PERSIST_COMM.x1018_identity.vendor_ID,
                                                 .productCode = OD_PERSIST_COMM.x1018_identity.productCode,
                                                 .revisionNumber = OD_PERSIST_COMM.x1018_identity.revisionNumber,
                                                 .serialNumber = OD_PERSIST_COMM.x1018_identity.serialNumber}};
    err = CO_LSSinit(s_co, &lss_address, &pending_node_id, &pending_bitrate);
    if (err != CO_ERROR_NO) {
        ESP_LOGE(TAG, "CO_LSSinit failed: %d", err);
        return false;
    }

    uint8_t active_node_id = pending_node_id;
    err = CO_CANopenInit(s_co, NULL, NULL, OD, NULL, NMT_CONTROL, FIRST_HB_TIME_MS, SDO_SRV_TIMEOUT_MS,
                         SDO_CLI_TIMEOUT_MS, false, active_node_id, &err_info);
    if (err != CO_ERROR_NO && err != CO_ERROR_NODE_ID_UNCONFIGURED_LSS) {
        ESP_LOGE(TAG, "CO_CANopenInit failed: %d (OD entry 0x%lx)", err, (unsigned long)err_info);
        return false;
    }
    err = CO_CANopenInitPDO(s_co, s_co->em, OD, active_node_id, &err_info);
    if (err != CO_ERROR_NO && err != CO_ERROR_NODE_ID_UNCONFIGURED_LSS) {
        ESP_LOGE(TAG, "CO_CANopenInitPDO failed: %d (OD entry 0x%lx)", err, (unsigned long)err_info);
        return false;
    }

    if (s_cfg.on_init != NULL) {
        s_cfg.on_init(s_co);
    }
    CO_CANsetNormalMode(s_co->CANmodule);
    ESP_LOGI(TAG, "running: node-ID 0x%02x, %u kbit/s%s", active_node_id, pending_bitrate,
             s_co->nodeIdUnconfigured ? " (node-ID unconfigured)" : "");
    return true;
}

static void mainline_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();
    int64_t last_us = esp_timer_get_time();

    for (;;) {
        CO_LOCK_OD(s_co->CANmodule);
        bool ok = comm_reset();
        CO_UNLOCK_OD(s_co->CANmodule);
        if (!ok) {
            ESP_LOGE(TAG, "CANopen start failed, mainline stopped");
            vTaskDelete(NULL);
        }
        wake = xTaskGetTickCount();

        CO_NMT_reset_cmd_t reset = CO_RESET_NOT;
        while (reset == CO_RESET_NOT) {
            int64_t now_us = esp_timer_get_time();
            reset = CO_process(s_co, false, (uint32_t)(now_us - last_us), NULL);
            last_us = now_us;
            vTaskDelayUntil(&wake, 1);
        }
        if (reset != CO_RESET_COMM) {
            ESP_LOGI(TAG, "reset node requested, restarting");
            esp_restart();
        }
        ESP_LOGI(TAG, "reset communication");
    }
}

static void realtime_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        CO_LOCK_OD(s_co->CANmodule);
        if (!s_co->nodeIdUnconfigured && s_co->CANmodule->CANnormal) {
            bool_t sync_was = false;
            const uint32_t dt_us = 1000;
            sync_was = CO_process_SYNC(s_co, dt_us, NULL);
            CO_process_RPDO(s_co, sync_was, dt_us, NULL);
            CO_process_TPDO(s_co, sync_was, dt_us, NULL);
            if (s_cfg.on_1ms != NULL) {
                s_cfg.on_1ms(s_co);
            }
        }
        CO_UNLOCK_OD(s_co->CANmodule);
        vTaskDelayUntil(&wake, 1);
    }
}

esp_err_t co_app_start(const co_app_config_t *cfg)
{
    uint32_t heap_used = 0;

    if (s_co != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (cfg != NULL) {
        s_cfg = *cfg;
    }
    s_co = CO_new(NULL, &heap_used);
    if (s_co == NULL) {
        ESP_LOGE(TAG, "CO_new: out of memory");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "CANopenNode objects: %lu bytes", (unsigned long)heap_used);

    co_port_init();
    OD_set_u16(OD_ENTRY_H1017_producerHeartbeatTime, 0, DEFAULT_HEARTBEAT_MS, true);

#if CONFIG_CANDIDATE_CAN_SELF_TEST
    co_selftest_start();
#endif

    xTaskCreate(mainline_task, "co_main", MAINLINE_STACK, NULL, MAINLINE_PRIO, NULL);
    xTaskCreate(realtime_task, "co_1ms", REALTIME_STACK, NULL, REALTIME_PRIO, NULL);
    return ESP_OK;
}
