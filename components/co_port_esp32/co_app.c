/*
 * CANopenNode application glue: tasks and the communication-reset sequence (docs/milestones/M1-port-design.md).
 * Structure follows CANopenNode example/main_blank.c.
 */

#include "co_app.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_system.h"

#include "OD.h"
#include "co_lss.h"
#include "co_store.h"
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

static const char *TAG = "co_app";

static CO_t *s_co;
static co_app_config_t s_cfg;

/* Node-ID and bitrate that CO_LSSinit() and CO_CANinit() use. Loaded from persistence once at start, changed by LSS
 * (CO_LSSinit keeps the pointers), so they must outlive every communication reset. */
static uint8_t s_pending_node_id;
static uint16_t s_pending_bitrate;

CO_t *co_app_get(void)
{
    return s_co;
}

/* One communication reset: everything from CO_CANinit to normal mode. Returns false on a fatal error. */
static bool comm_reset(uint16_t tx_hold_ms)
{
    uint32_t err_info = 0;
    CO_ReturnError_t err;

    OD_set_u32(OD_ENTRY_H1018_identity, 3, version_running(), true);
    OD_set_u32(OD_ENTRY_H1018_identity, 4, persist_get_serial(), true);

    err = CO_CANinit(s_co, NULL, s_pending_bitrate);
    if (err != CO_ERROR_NO) {
        ESP_LOGE(TAG, "CO_CANinit(%u kbit/s) failed: %d", s_pending_bitrate, err);
        return false;
    }

    CO_LSS_address_t lss_address = {.identity = {.vendorID = OD_PERSIST_COMM.x1018_identity.vendor_ID,
                                                 .productCode = OD_PERSIST_COMM.x1018_identity.productCode,
                                                 .revisionNumber = OD_PERSIST_COMM.x1018_identity.revisionNumber,
                                                 .serialNumber = OD_PERSIST_COMM.x1018_identity.serialNumber}};
    err = CO_LSSinit(s_co, &lss_address, &s_pending_node_id, &s_pending_bitrate);
    if (err != CO_ERROR_NO) {
        ESP_LOGE(TAG, "CO_LSSinit failed: %d", err);
        return false;
    }
    co_lss_init(s_co);

    uint8_t active_node_id = s_pending_node_id;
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
    if (tx_hold_ms > 0) {
        /* second half of the LSS bit timing switch: no frame may leave before this delay has passed */
        vTaskDelay(pdMS_TO_TICKS(tx_hold_ms));
    }
    CO_CANsetNormalMode(s_co->CANmodule);
    ESP_LOGI(TAG, "running: node-ID 0x%02x, %u kbit/s%s", active_node_id, s_pending_bitrate,
             s_co->nodeIdUnconfigured ? " (node-ID unconfigured)" : "");
    if (s_cfg.on_running != NULL) {
        s_cfg.on_running(s_co);
    }
    return true;
}

static void mainline_task(void *arg)
{
    TickType_t wake = xTaskGetTickCount();
    uint16_t tx_hold_ms = 0;

    for (;;) {
        CO_LOCK_OD(s_co->CANmodule);
        bool ok = comm_reset(tx_hold_ms);
        tx_hold_ms = 0;
        CO_UNLOCK_OD(s_co->CANmodule);
        if (!ok) {
            ESP_LOGE(TAG, "CANopen start failed, mainline stopped");
            vTaskDelete(NULL);
        }
        wake = xTaskGetTickCount();
        TickType_t last = wake;

        CO_NMT_reset_cmd_t reset = CO_RESET_NOT;
        while (reset == CO_RESET_NOT) {
            /* The time since the last call in whole ticks (docs/can-port.md): CANopenNode restarts the heartbeat timer
             * at its full period when it sends, so a sum of microseconds a little short of the period put the
             * heartbeat a tick late */
            TickType_t now = xTaskGetTickCount();
            reset = CO_process(s_co, false, (uint32_t)(now - last) * (1000000u / configTICK_RATE_HZ), NULL);
            last = now;
            if (co_lss_take_bitrate_switch(&tx_hold_ms)) {
                /* LSS "activate bit timing": silence, then a communication reset at the pending bitrate */
                CO_CANmodule_disable(s_co->CANmodule);
                vTaskDelay(pdMS_TO_TICKS(tx_hold_ms));
                reset = CO_RESET_COMM;
                break;
            }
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
#if ((CO_CONFIG_PDO) & CO_CONFIG_RPDO_ENABLE) != 0
            CO_process_RPDO(s_co, false, 1000, NULL);
#endif
#if ((CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE) != 0
            CO_process_TPDO(s_co, false, 1000, NULL);
#endif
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
    co_store_init(s_co);
    ESP_LOGI(TAG, "CANopenNode objects: %lu bytes", (unsigned long)heap_used);

    s_pending_node_id = persist_get_node_id();
    s_pending_bitrate = persist_get_bitrate_kbit();

    co_port_init();

#if CONFIG_CANDIDATE_CAN_SELF_TEST
    co_selftest_start();
#endif

    xTaskCreatePinnedToCore(mainline_task, "co_main", MAINLINE_STACK, NULL, MAINLINE_PRIO, NULL, CO_APP_TASK_CORE);
    xTaskCreatePinnedToCore(realtime_task, "co_1ms", REALTIME_STACK, NULL, REALTIME_PRIO, NULL, CO_APP_TASK_CORE);
    return ESP_OK;
}
