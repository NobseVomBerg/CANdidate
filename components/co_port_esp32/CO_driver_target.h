/*
 * CANopenNode target definitions for ESP32 on esp_twai (design: docs/milestones/M1-port-design.md).
 * Based on CANopenNode example/CO_driver_target.h.
 */

#ifndef CO_DRIVER_TARGET_H
#define CO_DRIVER_TARGET_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "esp_twai_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Stack configuration (defaults and flags: CANopenNode 301/CO_config.h).
 * Enabled: LSS slave, SDO block transfer, storage (0x1010/0x1011). Disabled: SDO client, LSS master, gateway, trace, and (OD of the
 * app has none of them) SYNC, TIME and the heartbeat consumer. PDO and EM: co_config_app.h of the app. */
#define CO_CONFIG_SDO_SRV                                                                                              \
    (CO_CONFIG_SDO_SRV_SEGMENTED | CO_CONFIG_SDO_SRV_BLOCK | CO_CONFIG_GLOBAL_FLAG_CALLBACK_PRE                        \
     | CO_CONFIG_GLOBAL_FLAG_TIMERNEXT | CO_CONFIG_GLOBAL_FLAG_OD_DYNAMIC)
#define CO_CONFIG_SDO_SRV_BUFFER_SIZE 900 /* minimum for block transfer */
#define CO_CONFIG_CRC16               (CO_CONFIG_CRC16_ENABLE) /* needed by SDO block transfer */
#define CO_CONFIG_SDO_CLI             (0)
#define CO_CONFIG_LSS                 (CO_CONFIG_LSS_SLAVE | CO_CONFIG_GLOBAL_FLAG_CALLBACK_PRE)
#define CO_CONFIG_GTW                 (0)
#define CO_CONFIG_TRACE               (0)
#define CO_CONFIG_STORAGE             (CO_CONFIG_STORAGE_ENABLE)
#define CO_CONFIG_SYNC                (0)
#define CO_CONFIG_TIME                (0)
#define CO_CONFIG_HB_CONS             (0)
/* PDO and emergency switches differ per app: <app>/config/co_config_app.h */
#include "co_config_app.h"

#define CO_LITTLE_ENDIAN
#define CO_SWAP_16(x) x
#define CO_SWAP_32(x) x
#define CO_SWAP_64(x) x
typedef uint_fast8_t bool_t;
typedef float float32_t;
typedef double float64_t;

/* Received frame as put into the RX queue by the driver (11-bit ID, bit 11 = RTR) */
typedef struct {
    uint16_t ident;
    uint8_t DLC;
    uint8_t data[8];
} CO_CANrxMsg_t;

#define CO_CANrxMsg_readIdent(msg) (((const CO_CANrxMsg_t*)(msg))->ident)
#define CO_CANrxMsg_readDLC(msg)   (((const CO_CANrxMsg_t*)(msg))->DLC)
#define CO_CANrxMsg_readData(msg)  (((const CO_CANrxMsg_t*)(msg))->data)

typedef struct {
    uint16_t ident; /* 11-bit ID, bit 11 = RTR */
    uint16_t mask;
    void* object;
    void (*CANrx_callback)(void* object, void* message);
} CO_CANrx_t;

/* The esp_twai driver queues a frame by pointer until on_tx_done, so every transmit
 * buffer embeds its own frame, pointing at the buffer's data. */
typedef struct {
    uint16_t ident; /* 11-bit ID */
    bool_t rtr;
    uint8_t DLC;
    uint8_t data[8];
    volatile bool_t bufferFull;
    volatile bool_t syncFlag;
    twai_frame_t frame;
} CO_CANtx_t;

typedef struct {
    void* CANptr;
    CO_CANrx_t* rxArray;
    uint16_t rxSize;
    CO_CANtx_t* txArray;
    uint16_t txSize;
    uint16_t CANerrorStatus;
    volatile bool_t CANnormal;
    volatile bool_t useCANrxFilters;
    volatile bool_t bufferInhibitFlag;
    volatile bool_t firstCANtxMessage;
    volatile uint16_t CANtxCount;
    uint32_t errOld;
    bool_t txOverflowSeen; /* CO_CAN_ERRTX_OVERFLOW was seen by CO_CANmodule_process() */
} CO_CANmodule_t;

/* Data storage object for one entry (co_store.c) */
typedef struct {
    void* addr;
    size_t len;
    uint8_t subIndexOD;
    uint8_t attr;
} CO_storage_entry_t;

/* Creates the locks, the RX queue and the dispatch task. Called by CO_CANmodule_init() and co_app_start(). */
void co_port_init(void);

/* Locks, implemented in CO_driver_esp32.c */
void co_port_lock_send(void);
void co_port_unlock_send(void);
void co_port_lock_od(void);
void co_port_unlock_od(void);
void co_port_enter_emcy(void);
void co_port_exit_emcy(void);

#define CO_LOCK_CAN_SEND(CAN_MODULE)   co_port_lock_send()
#define CO_UNLOCK_CAN_SEND(CAN_MODULE) co_port_unlock_send()

#define CO_LOCK_EMCY(CAN_MODULE)   co_port_enter_emcy()
#define CO_UNLOCK_EMCY(CAN_MODULE) co_port_exit_emcy()

#define CO_LOCK_OD(CAN_MODULE)   co_port_lock_od()
#define CO_UNLOCK_OD(CAN_MODULE) co_port_unlock_od()

#define CO_MemoryBarrier() __sync_synchronize()
#define CO_FLAG_READ(rxNew) ((rxNew) != NULL)
#define CO_FLAG_SET(rxNew)                                                                                             \
    {                                                                                                                  \
        CO_MemoryBarrier();                                                                                            \
        rxNew = (void*)1L;                                                                                             \
    }
#define CO_FLAG_CLEAR(rxNew)                                                                                           \
    {                                                                                                                  \
        CO_MemoryBarrier();                                                                                            \
        rxNew = NULL;                                                                                                  \
    }

#ifdef __cplusplus
}
#endif

#endif /* CO_DRIVER_TARGET_H */
