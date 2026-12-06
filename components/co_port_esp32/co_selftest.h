#pragma once

/* Self-test framework (self-test build only): the bus partner, SDO / LSS helpers and the stage bookkeeping that
 * survives restarts and the change between BL and FW. The steps of each app are in <app>/main/selftest_steps.c,
 * which implements selftest_app_run(). Design: docs/milestones/M1-port-design.md and M3-bootloader-app.md. */

#include "sdkconfig.h"

#if CONFIG_CANDIDATE_CAN_SELF_TEST

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t id;
    uint8_t dlc;
    uint8_t data[8];
    int64_t t_us;
} st_frame_t;

/* Implemented by the app. Runs the steps of one stage and ends with st_goto_stage() or st_finish(). */
void selftest_app_run(uint32_t stage);

/* Stage bookkeeping (NVS namespace selftest). A run starts at stage 0 after every reset that is not a software
 * reset. */
uint32_t st_stage(void);
void st_set_stage(uint32_t stage); /* store only; the caller restarts the app (BL / FW switch) */
void st_goto_stage(uint32_t stage); /* store, then esp_restart() */
void st_finish(void);               /* prints SELFTEST PASS or FAIL */

/* One line "SELFTEST <n> <name>: ok ..." or "FAIL <reason>"; counts failures. */
void __attribute__((format(printf, 4, 5))) st_report(int n, const char *name, bool ok, const char *fmt, ...);

/* Node-ID the test talks to (changed by the LSS steps) */
uint8_t st_node_id(void);
void st_set_node_id(uint8_t node_id);

/* Frames seen by the tap */
bool st_wait_frame(uint16_t id, int dlc_min, int first_byte, uint32_t timeout_ms, st_frame_t *out);
bool st_next_frame(uint32_t timeout_ms, st_frame_t *out); /* the next frame of any ID */
bool st_wait_bootup(uint8_t node_id, uint32_t timeout_ms);
bool st_any_bootup(uint32_t timeout_ms);
int st_heartbeat_period_ms(uint32_t timeout_ms); /* ms between two heartbeats, or -1 */
void st_queue_reset(void);

/* SDO. Return 0 on success, the abort code (never 0) or 1 on timeout / bad response. */
uint32_t st_sdo_read_u32(uint16_t index, uint8_t sub, uint32_t *value);
uint32_t st_sdo_write_u8(uint16_t index, uint8_t sub, uint8_t value);
uint32_t st_sdo_write_u16(uint16_t index, uint8_t sub, uint16_t value);
uint32_t st_sdo_write_u32(uint16_t index, uint8_t sub, uint32_t value);
int st_sdo_read_string(uint16_t index, uint8_t sub, char *out, size_t out_size); /* length or -1 */

/* LSS master request; with reply != NULL the answer with the same command specifier is awaited. */
bool st_lss(uint8_t cs, uint8_t b1, uint8_t b2, st_frame_t *reply);
bool st_lss_inquire_node_id(int *node_id);
bool st_nmt_reset_communication(void);

/* Frames with this ID (DLC 2, 16-bit sequence number below 256) are counted instead of queued, so that a flood does not
 * overflow the queue. */
void st_flood_start(uint16_t id);
void st_flood_stop(void);
uint32_t st_flood_count(void);
uint8_t st_flood_seen(uint32_t seq); /* how often this sequence number arrived */

bool st_near(int measured, int expected); /* within 20 % */

/* SDO download to the node (the self test as client). The data are read from flash. */
#define ST_SOURCE_FW_COPY 0x2A0000 /* written by tools/flash_all.py --selftest: copy of the FW image */
#define ST_SOURCE_AREA 0x100000

typedef struct {
    uint32_t address; /* raw flash address of the image */
    uint32_t size;    /* image length */
} st_source_t;

typedef struct {
    st_source_t src;
    bool block;               /* block transfer, else segmented */
    uint32_t flip_at;         /* offset of a byte whose lowest bit is inverted while sending, 0 = none */
    uint32_t abort_after;     /* the client aborts the transfer once this many bytes are confirmed, 0 = never */
    uint32_t end_timeout_ms;  /* wait for the answer to the last data / the end request, 0 = 10 s */
} st_download_t;

typedef struct {
    uint32_t abort_code;      /* 0 = ok (or aborted by the client), else the abort code of the node, 1 = no answer */
    bool client_aborted;
    uint32_t sent;            /* bytes confirmed by the node */
    uint32_t crc32;           /* CRC-32 over the bytes sent (the same as zlib.crc32) */
    int64_t duration_us;
    int max_heartbeat_gap_ms; /* largest gap between two heartbeats during the transfer, and the end of it */
    uint32_t heartbeats;
    int end_ms;               /* from the last request (last segment, block end) to its answer; -1 if not reached */
} st_download_result_t;

/* The length of the app image at address (checked as the IDF bootloader does), at most max_size bytes behind it */
bool st_source_from_flash(uint32_t address, uint32_t max_size, st_source_t *src);
void st_sdo_download(uint16_t index, uint8_t sub, const st_download_t *dl, st_download_result_t *res);
/* CRC-32 over the whole image, 0 if it cannot be read */
uint32_t st_source_crc32(const st_source_t *src);

#ifdef __cplusplus
}
#endif

#endif /* CONFIG_CANDIDATE_CAN_SELF_TEST */
