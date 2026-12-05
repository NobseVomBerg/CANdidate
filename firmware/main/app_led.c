#include "app_led.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board.h"
#include "co_app.h"
#include "OD.h"
#include "persist.h"

#define SAVE_DELAY_MS 2000
#define POLL_MS 100
#define SAVE_TASK_PRIO 1
#define SAVE_TASK_STACK 3072

/* Writers hold the OD lock, so they do not race each other. The save task only reads. */
static volatile uint8_t s_value;
static volatile uint32_t s_generation;
static volatile uint32_t s_change_tick;
static OD_extension_t s_extension;

static ODR_t led_write(OD_stream_t *stream, const void *buf, OD_size_t count, OD_size_t *count_written)
{
    ODR_t ret = OD_writeOriginal(stream, buf, count, count_written);

    if (ret == ODR_OK && stream->subIndex == 1 && count >= 1) {
        uint8_t v = *(const uint8_t *)buf;
        board_led_set(v & 1);
        s_value = v;
        s_change_tick = xTaskGetTickCount();
        s_generation++;
    }
    return ret;
}

/* The NVS write happens here, never in the 1 ms task. */
static void save_task(void *arg)
{
    uint32_t saved_generation = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        uint32_t generation = s_generation;
        if (generation != saved_generation && (xTaskGetTickCount() - s_change_tick) >= pdMS_TO_TICKS(SAVE_DELAY_MS)) {
            persist_set_led_state(s_value);
            saved_generation = generation;
        }
    }
}

void app_led_init(void)
{
    uint8_t v = persist_get_led_state();

    OD_set_u8(OD_ENTRY_H6200_writeOutput8_bit, 1, v, true);
    board_led_set(v & 1);
    s_value = v;

    s_extension.object = NULL;
    s_extension.read = OD_readOriginal;
    s_extension.write = led_write;
    OD_extension_init(OD_ENTRY_H6200_writeOutput8_bit, &s_extension);

    xTaskCreate(save_task, "led_save", SAVE_TASK_STACK, NULL, SAVE_TASK_PRIO, NULL);
}
