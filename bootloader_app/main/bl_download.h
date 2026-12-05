#pragma once

/* Program download (docs/milestones/M4-program-download.md): OD extension on 0x1F50:01. The SDO server hands over
 * the data in chunks (segmented and block transfer alike); the chunks go through bl_image and esp_ota_write into ota_0. */

#include <stdbool.h>

#include "co_app.h"

/* Call after bl_control_init() has set the FW state, before co_app_start() */
void bl_download_init(void);

/* True while a stream is open */
bool bl_download_active(void);

/* Ends an open stream without a result (client abort, timeout, restart, reset, clear): esp_ota_abort and 0x1F57 = 0x02.
 * Does nothing without an open stream. Call with the OD locked. */
void bl_download_abort(void);

/* From the 1 ms task (OD locked): the SDO server gives the OD no notice when the client aborts or the transfer times
 * out, so an open stream is ended as soon as the server is idle again. */
void bl_download_poll(CO_t *co);
