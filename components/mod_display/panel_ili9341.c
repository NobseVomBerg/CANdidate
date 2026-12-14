/*
 * ILI9341 driver of the display module (docs/modules/display.md) on IDF's esp_lcd SPI panel IO (DMA, D/C line). The
 * panel is set up and read once at PROBE_HZ, because its read cycle is 150 ns at the least, then driven at
 * CONFIG_CANDIDATE_DISPLAY_SPI_MHZ. Text strips go out in bands of BAND_ROWS pixel rows through one DMA buffer.
 *
 * The set-up values (power, VCOM, gamma) are those of the ESP-IDF example examples/peripherals/spi_master/lcd
 * (spi_master_example_main.c, public domain or CC0) for its ILI9341 panel.
 */

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include "board.h"
#include "bus_spi.h"
#include "font8x8.h"
#include "panel.h"

#if BOARD_PIN_DISPLAY_CS < 0 || BOARD_PIN_DISPLAY_DC < 0
#error "The board profile has no display pins: CANDIDATE_PIN_DISPLAY_CS and _DC (docs/hardware.md)"
#endif

#define PROBE_HZ 4000000 /* for the read at start: read cycle 150 ns at the least (data sheet) */
#define DRAW_HZ (CONFIG_CANDIDATE_DISPLAY_SPI_MHZ * 1000000)
#define RESET_MS 120 /* after a reset and after sleep out (data sheet) */
#define BAND_ROWS 8  /* pixel rows per DMA transfer */
#define QUEUE_DEPTH 2

#define CMD_SWRESET 0x01
#define CMD_RDDPM 0x0A /* read display power mode: 8 bits, no dummy clock */
#define CMD_SLPOUT 0x11
#define CMD_INVON 0x21
#define CMD_DISPON 0x29
#define CMD_CASET 0x2A
#define CMD_PASET 0x2B
#define CMD_RAMWR 0x2C
#define CMD_MADCTL 0x36

#define MADCTL_MY 0x80
#define MADCTL_MX 0x40
#define MADCTL_MV 0x20
#define MADCTL_BGR 0x08

#if CONFIG_CANDIDATE_DISPLAY_LANDSCAPE
#define MADCTL_TURN MADCTL_MV
#define WIDTH 320
#elif CONFIG_CANDIDATE_DISPLAY_LANDSCAPE_FLIPPED
#define MADCTL_TURN (MADCTL_MY | MADCTL_MX | MADCTL_MV)
#define WIDTH 320
#elif CONFIG_CANDIDATE_DISPLAY_PORTRAIT
#define MADCTL_TURN MADCTL_MX
#define WIDTH 240
#else /* portrait, turned by 180 degrees */
#define MADCTL_TURN MADCTL_MY
#define WIDTH 240
#endif
#define HEIGHT (320 + 240 - WIDTH)

#if CONFIG_CANDIDATE_DISPLAY_BGR
#define MADCTL_VALUE (MADCTL_TURN | MADCTL_BGR)
#else
#define MADCTL_VALUE MADCTL_TURN
#endif

#if BOARD_PIN_DISPLAY_BACKLIGHT >= 0
#define BL_MODE LEDC_LOW_SPEED_MODE
#define BL_TIMER LEDC_TIMER_0 /* the only LEDC user of the FW; another one takes another timer and channel */
#define BL_CHANNEL LEDC_CHANNEL_0
#define BL_BITS LEDC_TIMER_10_BIT
#define BL_FULL 1024u /* duty at 10 bits: always on */
#define BL_HZ 5000
#endif

/* Set-up after the reset: command, number of parameters, parameters */
static const uint8_t s_setup[] = {
    0xCF, 3, 0x00, 0x83, 0x30,             /* power control B */
    0xED, 4, 0x64, 0x03, 0x12, 0x81,       /* power on sequence control */
    0xE8, 3, 0x85, 0x01, 0x79,             /* driver timing control A */
    0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02, /* power control A: Vcore 1.6 V, DDVDH 5.6 V */
    0xF7, 1, 0x20,                         /* pump ratio control: DDVDH = 2 x VCI */
    0xEA, 2, 0x00, 0x00,                   /* driver timing control B */
    0xC0, 1, 0x26,                         /* power control 1: GVDD 4.75 V */
    0xC1, 1, 0x11,                         /* power control 2 */
    0xC5, 2, 0x35, 0x3E,                   /* VCOM control 1: VCOMH 4.025 V, VCOML -0.95 V */
    0xC7, 1, 0xBE,                         /* VCOM control 2 */
    0x3A, 1, 0x55,                         /* pixel format: 16 bit, RGB565 */
    0xB1, 2, 0x00, 0x1B,                   /* frame rate: 70 Hz */
    0xF2, 1, 0x08,                         /* 3-gamma off */
    0x26, 1, 0x01,                         /* gamma curve 1 */
    0xE0, 15, 0x1F, 0x1A, 0x18, 0x0A, 0x0F, 0x06, 0x45, 0x87, 0x32, 0x0A, 0x07, 0x02, 0x07, 0x05, 0x00, /* gamma + */
    0xE1, 15, 0x00, 0x25, 0x27, 0x05, 0x10, 0x09, 0x3A, 0x78, 0x4D, 0x05, 0x18, 0x0D, 0x38, 0x3A, 0x1F, /* gamma - */
    0xB7, 1, 0x07,                         /* entry mode */
    0xB6, 4, 0x0A, 0x82, 0x27, 0x00,       /* display function control */
    CMD_MADCTL, 1, MADCTL_VALUE,           /* orientation and colour order */
};

static const char *TAG = "ili9341";
static esp_lcd_panel_io_handle_t s_io;
static uint16_t *s_band; /* DMA buffer: WIDTH x BAND_ROWS pixels, high byte first */

static uint16_t wire(uint16_t rgb565)
{
    return (uint16_t)((rgb565 >> 8) | (rgb565 << 8)); /* the panel takes the high byte first */
}

static esp_err_t new_io(spi_host_device_t host, unsigned int hz)
{
    const esp_lcd_panel_io_spi_config_t cfg = {
        .cs_gpio_num = BOARD_PIN_DISPLAY_CS,
        .dc_gpio_num = BOARD_PIN_DISPLAY_DC,
        .spi_mode = 0,
        .pclk_hz = hz,
        .trans_queue_depth = QUEUE_DEPTH,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };

    return esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)host, &cfg, &s_io);
}

/* A command and its parameters, copied to RAM first: the DMA cannot read flash */
static esp_err_t command(uint8_t cmd, const uint8_t *param, size_t len)
{
    uint8_t buf[16];

    if (len > sizeof(buf)) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (len > 0) {
        memcpy(buf, param, len);
    }
    return esp_lcd_panel_io_tx_param(s_io, cmd, len > 0 ? buf : NULL, len);
}

/* Reset, set-up and sleep out at PROBE_HZ, then one read: does the panel answer? */
static esp_err_t setup(bool *answered)
{
#if BOARD_PIN_DISPLAY_RST >= 0
    const gpio_config_t rst = {.pin_bit_mask = 1ULL << BOARD_PIN_DISPLAY_RST, .mode = GPIO_MODE_OUTPUT};

    ESP_RETURN_ON_ERROR(gpio_config(&rst), TAG, "reset pin");
    gpio_set_level(BOARD_PIN_DISPLAY_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(1)); /* at least 10 us */
    gpio_set_level(BOARD_PIN_DISPLAY_RST, 1);
#else
    ESP_RETURN_ON_ERROR(command(CMD_SWRESET, NULL, 0), TAG, "software reset");
#endif
    vTaskDelay(pdMS_TO_TICKS(RESET_MS));
    for (size_t i = 0; i + 1 < sizeof(s_setup); i += 2u + s_setup[i + 1]) {
        ESP_RETURN_ON_ERROR(command(s_setup[i], &s_setup[i + 2], s_setup[i + 1]), TAG, "command 0x%02x", s_setup[i]);
    }
#if CONFIG_CANDIDATE_DISPLAY_INVERT
    ESP_RETURN_ON_ERROR(command(CMD_INVON, NULL, 0), TAG, "inversion");
#endif
    ESP_RETURN_ON_ERROR(command(CMD_SLPOUT, NULL, 0), TAG, "sleep out");
    vTaskDelay(pdMS_TO_TICKS(RESET_MS));
#if BOARD_PIN_SPI_MISO >= 0
    uint32_t mode = 0; /* a whole word for the DMA, the byte lands in its low 8 bits */

    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_rx_param(s_io, CMD_RDDPM, &mode, 1), TAG, "read");
    mode &= 0xFF;
    *answered = mode != 0x00 && mode != 0xFF; /* MISO is pulled up: nobody answering reads 0xFF */
    ESP_LOGI(TAG, "power mode 0x%02lx", (unsigned long)mode);
#else
    *answered = false;
#endif
    return ESP_OK;
}

/* The window for the rows y0 .. y0 + rows - 1 across the full width. tx_param waits until the band before has left
 * the buffer (esp_lcd_panel_io.h), so the buffer is free when this returns. */
static esp_err_t window(uint16_t y0, uint16_t rows)
{
    const uint16_t x1 = WIDTH - 1;
    const uint16_t y1 = y0 + rows - 1;
    const uint8_t col[4] = {0, 0, x1 >> 8, x1 & 0xFF};
    const uint8_t row[4] = {y0 >> 8, y0 & 0xFF, y1 >> 8, y1 & 0xFF};

    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(s_io, CMD_CASET, col, sizeof(col)), TAG, "columns");
    return esp_lcd_panel_io_tx_param(s_io, CMD_PASET, row, sizeof(row));
}

esp_err_t panel_draw_text(uint16_t y, uint16_t h, uint16_t x, const char *text, uint8_t scale, uint16_t fg, uint16_t bg)
{
    const size_t len = strlen(text);
    const uint32_t text_w = (uint32_t)len * 8u * scale;
    const uint32_t text_h = 8u * scale;
    const uint32_t top = h > text_h ? (h - text_h) / 2u : 0; /* the glyphs centred in the strip */
    const uint16_t on = wire(fg);
    const uint16_t off = wire(bg);

    if (s_band == NULL || scale == 0 || y >= HEIGHT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (h > HEIGHT - y) {
        h = HEIGHT - y;
    }
    for (uint16_t band = 0; band < h; band += BAND_ROWS) {
        const uint16_t rows = h - band < BAND_ROWS ? h - band : BAND_ROWS;

        ESP_RETURN_ON_ERROR(window(y + band, rows), TAG, "window");
        for (uint16_t r = 0; r < rows; r++) {
            uint16_t *line = s_band + (size_t)r * WIDTH;
            const uint32_t py = (uint32_t)band + r;

            for (uint32_t px = 0; px < WIDTH; px++) {
                line[px] = off;
            }
            if (py < top || py - top >= text_h) {
                continue;
            }
            for (uint32_t gx = 0; gx < text_w && x + gx < WIDTH; gx++) {
                if (font8x8_text_pixel(text, len, scale, gx, py - top)) {
                    line[x + gx] = on;
                }
            }
        }
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_color(s_io, CMD_RAMWR, s_band, (size_t)WIDTH * rows * 2u), TAG,
                            "pixels");
    }
    return ESP_OK;
}

esp_err_t panel_fill(uint16_t color)
{
    return panel_draw_text(0, HEIGHT, 0, "", 1, color, color);
}

static esp_err_t backlight_init(void)
{
#if BOARD_PIN_DISPLAY_BACKLIGHT >= 0
    const ledc_timer_config_t timer = {
        .speed_mode = BL_MODE,
        .duty_resolution = BL_BITS,
        .timer_num = BL_TIMER,
        .freq_hz = BL_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = BOARD_PIN_DISPLAY_BACKLIGHT,
        .speed_mode = BL_MODE,
        .channel = BL_CHANNEL,
        .timer_sel = BL_TIMER,
        .duty = BL_FULL, /* as before: the pull-up on the breakout keeps the backlight on until here */
        .hpoint = 0,
    };

    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");
    return ledc_channel_config(&channel);
#else
    return ESP_OK;
#endif
}

void panel_set_backlight(uint8_t percent)
{
#if BOARD_PIN_DISPLAY_BACKLIGHT >= 0
    if (percent > 100) {
        percent = 100;
    }
    ledc_set_duty(BL_MODE, BL_CHANNEL, BL_FULL * percent / 100u);
    ledc_update_duty(BL_MODE, BL_CHANNEL);
#else
    (void)percent;
#endif
}

esp_err_t panel_init(panel_size_t *size, bool *answered)
{
    spi_host_device_t host;

    *answered = false;
    ESP_RETURN_ON_ERROR(bus_spi_get(&host), TAG, "SPI bus");
    ESP_RETURN_ON_ERROR(new_io(host, PROBE_HZ), TAG, "panel IO");
    esp_err_t err = setup(answered);
    esp_lcd_panel_io_del(s_io); /* the read is done: the same device again, at the drawing clock */
    s_io = NULL;
    ESP_RETURN_ON_ERROR(err, TAG, "set-up");
    ESP_RETURN_ON_ERROR(new_io(host, DRAW_HZ), TAG, "panel IO");
    s_band = spi_bus_dma_memory_alloc(host, (size_t)WIDTH * BAND_ROWS * sizeof(uint16_t), 0);
    ESP_RETURN_ON_FALSE(s_band != NULL, ESP_ERR_NO_MEM, TAG, "band buffer");
    ESP_RETURN_ON_ERROR(panel_fill(0x0000), TAG, "clear");
    ESP_RETURN_ON_ERROR(command(CMD_DISPON, NULL, 0), TAG, "display on");
    ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");
    size->width = WIDTH;
    size->height = HEIGHT;
    ESP_LOGI(TAG, "%dx%d at %d MHz, %s", WIDTH, HEIGHT, CONFIG_CANDIDATE_DISPLAY_SPI_MHZ,
             *answered ? "the panel answered" : "no answer from the panel");
    return ESP_OK;
}
