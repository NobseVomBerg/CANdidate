# Module: display

**Purpose:** a status page of the node, or four text lines written over SDO,
on a panel chosen in Kconfig. First panel: an ILI9341 colour TFT on the
shared SPI bus.

**Status:** in progress (M8 step 3, FW 1.2.1; on the board, brightness
open) — **Used by:** FW, setup `tft` — **Mask bit:** 2 (`MODULE_BIT_DISPLAY`)
— **Test cases:** TC9401–9407 ([bench/README.md](../../bench/README.md))

## Hardware

| Kconfig symbol | Meaning | Default |
|---|---|---|
| `CANDIDATE_DISPLAY_ENABLE` | builds the module | n; y in `setups/tft.defaults` |
| `CANDIDATE_DISPLAY_ILI9341` | panel: ILI9341, 240×320, SPI (the only choice so far); selects `CANDIDATE_BUS_SPI` | y |
| `CANDIDATE_DISPLAY_LANDSCAPE`, `…_LANDSCAPE_FLIPPED`, `…_PORTRAIT`, `…_PORTRAIT_FLIPPED` | orientation | landscape, 320×240 |
| `CANDIDATE_DISPLAY_SPI_MHZ` | SPI clock for drawing; the data sheet allows 10 MHz, the Adafruit breakout draws cleanly at 40 MHz on a breadboard (M8) | 40 |
| `CANDIDATE_DISPLAY_BGR`, `CANDIDATE_DISPLAY_INVERT` | colour order BGR, inverted colours | y, n |

- Pins: the SPI bus and the display pins of the board profile
  ([hardware.md](../hardware.md)). Bus: `components/bus_spi` (VSPI, DMA),
  later shared with the SD card of the logger, which brings its own CS.
- Tested panel: Adafruit 2.4" TFT breakout, product 2478: ILI9341, level
  shifters (74LVC245), 3.3 V regulator, backlight transistor, a microSD slot
  on the same SPI lines, resistive touch (not used).

| Breakout pin | `d1mini32` | Note |
|---|---|---|
| GND, Vin | GND, 3V3 | Lite has a 1 kΩ pull-up to Vin: keep Vin at 3V3; the regulator then runs in dropout, the backlight may be dimmer (verify in M8) |
| CLK, MISO, MOSI | IO18 (D5), IO19 (D6), IO23 (D7) | MISO only for 0x2400:07 |
| CS, D/C | IO5 (D8), IO13 (TCK) | TCK: inner row, the pin below 3V3 |
| Lite | IO4 | outer row; optional, open = full brightness |
| CCS | 3Vo of the breakout (short jumper) | holds the card slot deselected |
| RST, Y+, X+, Y−, X−, IM0–IM3, CD | – | the breakout resets the panel at power-on |

- **SPI mode:** close the solder jumpers IM1, IM2 and IM3 on the back
  (IM = 1110). Open, the panel stays in 8-bit parallel mode and ignores SPI:
  it stays white, the log says "power mode 0xff" and 0x2400:07 = 1. Wires
  from the pins IM1, IM2, IM3 to 3Vo do the same.
- **No SD card in the slot:** it shares CLK, MOSI and MISO with the panel.

![Wiring of the d1mini32 with the Adafruit 2.4" TFT breakout, seen from its back](../../data/20261015%20ESP32%20MiniBoards%20diymore/Wiring%20ESP32%20Mini%20and%20Adafruit%202.4%20TFT.svg)

## Object dictionary

| Index | Name | Type | Access | PDO | Note |
|---|---|---|---|---|---|
| 0x2400:01 | Page | u8 | rw | no | 0 = status page, 1 = text page; above: abort 0x06090031 |
| 0x2400:02–:05 | Line 1–4 | VISIBLE_STRING, 20 | rw | no | the text page; bytes outside ASCII 0x20–0x7E show `?` |
| 0x2400:06 | Brightness | u8 | rw | no | backlight in %, 0–100; above: abort; no effect without a backlight pin |
| 0x2400:07 | Status | u8 | ro | no | 0 = the panel answered at start, 1 = no answer (yet), 2 = start failed |

From `components/mod_display/od/display.xdd`, only in the OD of a setup with
the module. Status 1 also covers "not yet" (the panel is read once, about
0.3 s after the start) and a panel whose MISO is not wired; drawing goes on
(verify in M8).

## Persistence

| Namespace / key | Type | Default | Written when |
|---|---|---|---|
| `cfg` / `od_fw`: 0x2400 is in `PERSIST_COMM` | blob | the XDD defaults | 0x1010 save |

- CANopenNode keeps a record in one storage group, so 0x1010 stores page,
  lines and brightness, and the status too, which every start overwrites.
- The setup has its own layout number: a block stored by the reference FW is
  ignored and the other way round ([object-dictionary.md](../object-dictionary.md)).

## Behaviour

- `mod_display_init()` (before the stack starts) sets the status to 1,
  attaches the range check of :01 and :06 and starts the task: priority 2,
  no core affinity. The SPI interrupt runs on core 0.
- The task resets the panel by command, sets it up and reads its power mode
  (0x0A) at 4 MHz, the read clock of the data sheet (the breakout answers
  0x98); then it draws at the configured clock: black, display on, backlight
  by PWM (LEDC timer 0, channel 0, 5 kHz). One DMA buffer of 320 × 8 pixels
  (5 kB).
- Every 200 ms (at most 5 updates per second) it copies under the OD lock:
  0x2400, 0x2000:05, 0x1003 (count, newest entry), the NMT state; node-ID and
  bitrate come from the hook after each communication reset. It redraws only
  rows that changed. After a page change it draws every row of the new page
  over the old one and blanks the strip below the last row, without a clear
  first. A whole picture takes 54 ms at 40 MHz (FW 1.2.0 with a clear first:
  223 ms at 10 MHz; both from the log at the start).
- Status page (scale 2 in landscape, 20 characters): FW version, node-ID,
  bitrate, NMT state, module mask, the newest EMCY code of 0x1003 and the
  number of entries (red unless 0000). Rows of other modules come behind
  their `OD_MOD_<MOD>` in `display.c` (climate: 0x6401:01, 0x6402:01; verify
  with the setup `climate_tft`).
- Text page: each line centred and as large as it fits: scale 3 up to 13
  characters, 2 up to 20 (landscape).
- No EMCY. The free heap after the start is in the log ("display: running,
  free heap …"): about 261 000 bytes in `tft`, all DMA-capable, the largest
  DMA block 131 072 bytes (M8).

## Files

| Path | Content |
|---|---|
| `components/mod_display/` | `CMakeLists.txt`, `Kconfig`, `include/mod_display.h`, `display.c` (task, pages, OD), `panel.h`, `panel_ili9341.c`, `font8x8.c/.h` (public-domain 8×8 font) |
| `components/mod_display/od/display.xdd` | OD fragment (`python tools/od_export.py firmware`) |
| `components/bus_spi/` | the shared SPI bus |
| `setups/tft.defaults` | the setup; build folder `firmware/build_tft` |

## Acceptance

- [x] The reference FW and the BL keep their images; `tft` builds without
      warnings (image: 301 392 bytes in FW 1.2.1, 44 kB more than the
      reference).
- [x] On the board ([M8](../milestones/M8-display-motion.md)): status page
      with its colours, NMT and EMCY rows; text lines, page, the range
      aborts, store and restore, the switch to the reference FW and back,
      status 0; free heap noted above.
- [ ] Brightness (Lite on IO4); status 1 with MISO unplugged.
- [x] Heartbeat timing unchanged with the display running (FW 1.2.2, the
      port counts ticks: [can-port.md](../can-port.md)): every interval
      1000 ms over 120 s, idle and with a page change every 3 s, as with the
      reference FW (median 999.99 ms, max 1000.18 ms).
