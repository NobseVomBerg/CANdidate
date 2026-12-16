/*
 * Module display (docs/modules/display.md): a status page of the node or four text lines on the panel of the Kconfig
 * choice, controlled by 0x2400 (:01 page, :02..:05 lines, :06 brightness, :07 status). A task below the CANopen tasks
 * copies what it shows from the OD under the OD lock every PERIOD_MS, builds the page as rows of text and redraws only
 * the rows that changed. Panel-neutral: the panel driver (panel.h) draws a row with font8x8.
 */

#include "mod_display.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"

#include "CANopen.h"
#include "OD.h"
#include "od_layout.h"
#include "version.h"

#include "panel.h"

#define TASK_PRIO 2 /* below the CANopen tasks (5 to 7), docs/modules/README.md */
#define TASK_STACK 4096
#define PERIOD_MS 200 /* at most 5 updates per second */

#define SUB_PAGE 1
#define SUB_LINE_1 2
#define LINES 4
#define SUB_BRIGHTNESS 6
#define SUB_STATUS 7
#define PAGE_TEXT 1 /* 0: status page */
#define BRIGHTNESS_MAX 100
#define LINE_LEN (sizeof(OD_PERSIST_COMM.x2400_display.line1) - 1) /* characters of a line, from the OD */

#define STATUS_OK 0        /* the panel answered at start */
#define STATUS_NO_ANSWER 1 /* until the panel answered at start, and for good if it did not */
#define STATUS_FAILED 2    /* the start failed (SPI bus, memory; see the log): nothing is drawn */

#define ROWS_MAX 10
#define COLS_MAX 40      /* 320 pixels of 8-pixel characters */
#define STATUS_COLS 20   /* the status page uses scale 2 where 20 characters fit across */
#define TEXT_SCALE_MAX 3 /* the text page: up to 13 characters of 24 x 24 pixels across 320 */

#define BLACK 0x0000
#define WHITE 0xFFFF
#define CYAN 0x07FF
#define RED 0xF800

static_assert(LINE_LEN <= COLS_MAX, "a text line must fit a row");

typedef struct {
    char text[COLS_MAX + 1];
    uint16_t x, y, h; /* the strip y .. y + h - 1, text from column x; h = 0: no row */
    uint8_t scale;
    uint16_t fg;
} row_t;

typedef struct {
    row_t rows[ROWS_MAX];
} frame_t;

/* What the pages show, copied under the OD lock */
typedef struct {
    uint8_t page;
    uint8_t brightness;
    char lines[LINES][LINE_LEN + 1];
    uint8_t node_id;
    uint16_t kbit;
    uint8_t nmt;
    uint32_t mask;
    uint8_t emcy_count;
    uint32_t emcy_last;
#ifdef OD_MOD_CLIMATE
    int16_t temperature; /* 0x6401:01, 0.01 degC */
    int32_t pressure;    /* 0x6402:01, Pa */
#endif
} snapshot_t;

static const char *TAG = "display";
static OD_extension_t s_extension;
/* The stack, from the first communication reset on: then the OD lock exists (co_app_get() is set before it does) */
static CO_t *volatile s_co;
static volatile uint8_t s_node_id;
static volatile uint16_t s_kbit;
static volatile uint8_t s_status = STATUS_NO_ANSWER;

/* SDO writes to 0x2400: page and brightness are checked, everything else is stored as written */
static ODR_t od_write(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    if (count == 1 && stream->subIndex == SUB_PAGE && *(const uint8_t *)buf > PAGE_TEXT) {
        return ODR_VALUE_HIGH;
    }
    if (count == 1 && stream->subIndex == SUB_BRIGHTNESS && *(const uint8_t *)buf > BRIGHTNESS_MAX) {
        return ODR_VALUE_HIGH;
    }
    return OD_writeOriginal(stream, buf, count, count_written);
}

/* False before the first communication reset. Also writes the status into 0x2400:07. */
static bool take_snapshot(snapshot_t *s)
{
    CO_t *co = s_co;

    if (co == NULL) {
        return false;
    }
    memset(s, 0, sizeof(*s));
    CO_LOCK_OD(co->CANmodule);
    OD_set_u8(OD_ENTRY_H2400, SUB_STATUS, s_status, true);
    OD_get_u8(OD_ENTRY_H2400, SUB_PAGE, &s->page, true);
    OD_get_u8(OD_ENTRY_H2400, SUB_BRIGHTNESS, &s->brightness, true);
    for (int i = 0; i < LINES; i++) {
        const char *line = OD_getPtr(OD_ENTRY_H2400, SUB_LINE_1 + i, 0, NULL);

        if (line != NULL) {
            memcpy(s->lines[i], line, strnlen(line, LINE_LEN));
        }
    }
    OD_get_u32(OD_ENTRY_H2000, 5, &s->mask, true);
    OD_get_u8(OD_ENTRY_H1003, 0, &s->emcy_count, false); /* through the stack's extension: the error history */
    if (s->emcy_count > 0) {
        OD_get_u32(OD_ENTRY_H1003, 1, &s->emcy_last, false);
    }
#ifdef OD_MOD_CLIMATE
    /* The values of the other modules of this build (docs/modules/display.md). Verify with setup climate_tft. */
    OD_get_i16(OD_find(OD, 0x6401), 1, &s->temperature, true);
    OD_get_i32(OD_find(OD, 0x6402), 1, &s->pressure, true);
#endif
    s->nmt = (uint8_t)CO_NMT_getInternalState(co->NMT);
    s->node_id = s_node_id;
    s->kbit = s_kbit;
    CO_UNLOCK_OD(co->CANmodule);
    return true;
}

static const char *nmt_name(uint8_t state)
{
    switch (state) {
    case CO_NMT_OPERATIONAL:
        return "OPERATIONAL";
    case CO_NMT_PRE_OPERATIONAL:
        return "PRE-OP";
    case CO_NMT_STOPPED:
        return "STOPPED";
    default:
        return "INIT";
    }
}

/* Row n of a page that is a list: the strip n * pitch, text from column 0; returns its text */
static char *list_row(frame_t *f, int n, uint16_t pitch, uint8_t scale, uint16_t fg)
{
    row_t *r = &f->rows[n];

    r->y = (uint16_t)(n * pitch);
    r->h = pitch;
    r->scale = scale;
    r->fg = fg;
    return r->text;
}

/* Status page: one value per row, scale 2 where STATUS_COLS characters fit across, else 1 */
static void status_page(frame_t *f, const snapshot_t *s, const panel_size_t *size)
{
    const uint8_t scale = size->width >= STATUS_COLS * 16 ? 2 : 1;
    const uint16_t pitch = 12u * scale;
    const size_t cols = size->width / (8u * scale);
    const size_t n_max = COLS_MAX + 1;
    int n = 0;

    snprintf(list_row(f, n++, pitch, scale, CYAN), n_max, "CANdidate FW %s", version_running_str());
    if (s->node_id == 0xFF) {
        snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "Node-ID  none (LSS)");
    } else {
        snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "Node-ID  0x%02X", s->node_id);
    }
    snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "Bitrate  %u kbit/s", s->kbit);
    snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "NMT      %s", nmt_name(s->nmt));
    snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "Modules  0x%08lX", (unsigned long)s->mask);
    if (s->emcy_count == 0) {
        snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "EMCY     none");
    } else {
        const unsigned int code = s->emcy_last & 0xFFFFu; /* 0x1003: the error code in bits 0..15 */

        snprintf(list_row(f, n++, pitch, scale, code != 0 ? RED : WHITE), n_max, "EMCY     %04X (%u)", code,
                 s->emcy_count);
    }
#ifdef OD_MOD_CLIMATE
    {
        const int t = s->temperature;
        const long p = (long)s->pressure;

        snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "Temp     %s%d.%02d C", t < 0 ? "-" : "",
                 (t < 0 ? -t : t) / 100, (t < 0 ? -t : t) % 100);
        snprintf(list_row(f, n++, pitch, scale, WHITE), n_max, "Pressure %ld.%02ld hPa", p / 100, p % 100);
    }
#endif
    for (int i = 0; i < n; i++) {
        f->rows[i].text[cols] = '\0';
    }
}

/* Text page: the four lines, each as large as it fits (scale 3, 2 or 1), centred in a quarter of the height */
static void text_page(frame_t *f, const snapshot_t *s, const panel_size_t *size)
{
    const uint16_t slot = size->height / LINES;

    for (int i = 0; i < LINES; i++) {
        row_t *r = &f->rows[i];
        const size_t len = strlen(s->lines[i]);
        uint8_t scale = TEXT_SCALE_MAX;

        while (scale > 1 && len * 8u * scale > size->width) {
            scale--;
        }
        memcpy(r->text, s->lines[i], len + 1);
        r->x = len * 8u * scale < size->width ? (uint16_t)((size->width - len * 8u * scale) / 2u) : 0;
        r->y = (uint16_t)(i * slot);
        r->h = slot;
        r->scale = scale;
        r->fg = WHITE;
    }
}

/* Draws the rows of f that differ from what the panel shows. After a page change (all) it draws every row of f over
 * the old page and blanks the strip below the last one: the rows of a page are contiguous from the top, so no pixel
 * of the old page stays and the panel needs no clear first. */
static void draw(const frame_t *f, frame_t *shown, bool all, uint16_t height)
{
    uint16_t bottom = 0; /* the first pixel row below the rows of f */

    for (int i = 0; i < ROWS_MAX; i++) {
        const row_t *r = &f->rows[i];
        const row_t *old = &shown->rows[i];
        esp_err_t err = ESP_OK;

        if (r->h > 0 && r->y + r->h > bottom) {
            bottom = (uint16_t)(r->y + r->h);
        }
        if (!all && memcmp(r, old, sizeof(*r)) == 0) {
            continue;
        }
        if (r->h > 0) {
            err = panel_draw_text(r->y, r->h, r->x, r->text, r->scale, r->fg, BLACK);
        } else if (!all && old->h > 0) {
            err = panel_draw_text(old->y, old->h, 0, "", 1, BLACK, BLACK); /* a row that went away */
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "drawing failed: %s", esp_err_to_name(err));
        }
        memcpy(&shown->rows[i], r, sizeof(*r));
    }
    if (all && bottom < height) {
        const esp_err_t err = panel_draw_text(bottom, (uint16_t)(height - bottom), 0, "", 1, BLACK, BLACK);

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "blanking failed: %s", esp_err_to_name(err));
        }
    }
}

static void display_task(void *arg)
{
    static frame_t shown; /* what the panel shows */
    panel_size_t size = {0};
    bool answered = false;
    int page = -1;
    int brightness = -1;
    bool logged = false;

    (void)arg;
    esp_err_t err = panel_init(&size, &answered);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "the panel did not start: %s", esp_err_to_name(err));
    }
    s_status = err != ESP_OK ? STATUS_FAILED : answered ? STATUS_OK : STATUS_NO_ANSWER;

    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        snapshot_t snap;
        frame_t next;

        if (take_snapshot(&snap)) {
            if (s_status == STATUS_FAILED) {
                vTaskDelete(NULL); /* 0x2400:07 says so now */
            }
            if (snap.brightness != brightness) {
                panel_set_backlight(snap.brightness);
                brightness = snap.brightness;
            }
            memset(&next, 0, sizeof(next));
            if (snap.page == PAGE_TEXT) {
                text_page(&next, &snap, &size);
            } else {
                status_page(&next, &snap, &size);
            }
            const bool all = snap.page != page; /* a page change: every row, no clear first (draw) */
            page = snap.page;
            draw(&next, &shown, all, size.height);
            if (!logged) {
                logged = true;
                ESP_LOGI(TAG, "running, free heap %u bytes (DMA-capable %u, largest DMA block %u)",
                         (unsigned int)esp_get_free_heap_size(), (unsigned int)heap_caps_get_free_size(MALLOC_CAP_DMA),
                         (unsigned int)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
            }
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(PERIOD_MS));
    }
}

void mod_display_init(void)
{
    /* Before the stack runs, so no OD lock yet. A status that 0x1010 restored belongs to another start. */
    OD_set_u8(OD_ENTRY_H2400, SUB_STATUS, STATUS_NO_ANSWER, true);
    s_extension.object = NULL;
    s_extension.read = OD_readOriginal;
    s_extension.write = od_write;
    OD_extension_init(OD_ENTRY_H2400, &s_extension);
    if (xTaskCreate(display_task, "display", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no display task");
        s_status = STATUS_FAILED;
        OD_set_u8(OD_ENTRY_H2400, SUB_STATUS, STATUS_FAILED, true);
    }
}

void mod_display_on_comm_reset(CO_t *co)
{
    s_node_id = co->LSSslave->activeNodeID; /* 0xFF: no node-ID yet, LSS only */
    s_kbit = *co->LSSslave->pendingBitRate; /* the stack has just started with it: the bitrate in use */
    OD_set_u8(OD_ENTRY_H2400, SUB_STATUS, s_status, true);
    s_co = co;
}
