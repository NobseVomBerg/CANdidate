#pragma once

/* The 8 x 8 bitmap font of the display module (font8x8.c, public domain) and the text raster every panel driver uses */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FONT8X8_FIRST 0x20 /* the glyphs: printable ASCII */
#define FONT8X8_LAST 0x7E

/* The 8 rows of the glyph of c, top row first; bit 0 of a row is its leftmost pixel. Outside 0x20..0x7E: '?' */
const uint8_t *font8x8_glyph(char c);

/* True if pixel (x, y) of the first len characters of text, drawn at scale from (0, 0), is set */
bool font8x8_text_pixel(const char *text, size_t len, uint8_t scale, uint32_t x, uint32_t y);
