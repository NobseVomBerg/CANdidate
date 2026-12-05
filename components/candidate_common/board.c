#include "board.h"

#include "driver/gpio.h"

static bool s_led_on;

void board_led_init(void)
{
#if CONFIG_CANDIDATE_PIN_LED >= 0
    gpio_reset_pin(CONFIG_CANDIDATE_PIN_LED);
    gpio_set_direction(CONFIG_CANDIDATE_PIN_LED, GPIO_MODE_OUTPUT);
    board_led_set(false);
#endif
}

void board_led_set(bool on)
{
    s_led_on = on;
#if CONFIG_CANDIDATE_PIN_LED >= 0
#ifdef CONFIG_CANDIDATE_LED_ACTIVE_LOW
    on = !on;
#endif
    gpio_set_level(CONFIG_CANDIDATE_PIN_LED, on);
#else
    (void)on;
#endif
}

bool board_led_get(void)
{
    return s_led_on;
}
