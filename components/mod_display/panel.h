#pragma once

/* What a panel driver offers the display module: one driver per panel of the Kconfig choice (panel_<chip>.c). It draws
 * full-width strips of text with font8x8 and owns its bus device, its buffer and the backlight. Colours are RGB565; a
 * 1-bit panel (SSD1306) shows a pixel where the colour is not the background. */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint16_t width; /* pixels in the configured orientation */
    uint16_t height;
} panel_size_t;

/* Reset and set up the panel, clear it to black and switch it on. *answered: the panel answered a read at start (false
 * without a MISO pin). Once, from the display task. */
esp_err_t panel_init(panel_size_t *size, bool *answered);
/* The strip of pixel rows y .. y + h - 1 across the full width in bg, with text from column x at scale (1: 8 x 8 pixels
 * per character), centred in the strip's height and cut at the right edge */
esp_err_t panel_draw_text(uint16_t y, uint16_t h, uint16_t x, const char *text, uint8_t scale, uint16_t fg,
                          uint16_t bg);
/* The whole panel in one colour */
esp_err_t panel_fill(uint16_t color);
/* Backlight 0..100 %; no effect without a backlight pin (then always full) */
void panel_set_backlight(uint8_t percent);
