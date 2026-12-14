# Hardware

## Rule: no pin numbers in code

Every pin and every optional feature comes from a **board profile**. Code uses
the Kconfig symbols below through `components/candidate_common/board.h`.

| Kconfig symbol | Meaning | `-1` allowed |
|---|---|---|
| `CANDIDATE_PIN_CAN_TX` | TWAI TX → transceiver TXD | no |
| `CANDIDATE_PIN_CAN_RX` | TWAI RX ← transceiver RXD | no |
| `CANDIDATE_PIN_LED` | status / application LED | yes (no LED) |
| `CANDIDATE_LED_ACTIVE_LOW` | LED polarity | – |
| `CANDIDATE_PIN_RECOVERY` | recovery jumper to GND | yes (no jumper) |
| `CANDIDATE_PIN_SPI_SCK`, `_SPI_MOSI`, `_SPI_MISO` | SPI bus of the modules (`components/bus_spi`) | yes (no SPI) |
| `CANDIDATE_PIN_DISPLAY_CS`, `_DISPLAY_DC` | SPI display: chip select, data/command | yes (no display) |
| `CANDIDATE_PIN_DISPLAY_RST` | display reset | yes (reset by command) |
| `CANDIDATE_PIN_DISPLAY_BACKLIGHT` | display backlight, PWM | yes (full brightness) |
| `CANDIDATE_HW_VARIANT` | default for `hw_variant` (u16) | – |

- The symbols are defined once in `components/candidate_common/Kconfig`.
- A board profile is a file `boards/<name>.defaults` with these symbols plus
  the bootloader options that repeat a pin
  (`CONFIG_BOOTLOADER_NUM_PIN_FACTORY_RESET`) and the flash size.
- Both apps build with `idf.py -D BOARD=<name> build`; the shared
  `cmake/candidate.cmake` appends the board file to `SDKCONFIG_DEFAULTS`.
  Default board: `d1mini32`.
- `sdkconfig` in each app folder is generated (not in git) and keeps the
  values it already has: a changed board or setup file or another `BOARD` does
  not reach it. After such a change delete `bootloader_app/sdkconfig` and
  `firmware/sdkconfig` (self test: `build_selftest/sdkconfig`, setup:
  `build_<setup>/sdkconfig`) before building.
- A module that needs pins (see [modules/](modules/)) adds its own symbols the
  same way and lists them in its module file.

## Adding a board

1. Copy `boards/d1mini32.defaults` to `boards/<name>.defaults`.
2. Set pins, features, flash size and a new `CANDIDATE_HW_VARIANT`.
3. Add a row to the table below.
4. Build both apps and run the M1 acceptance on the board.

## Boards

| Profile | Board | Module | HW variant | Flash |
|---|---|---|---|---|
| `d1mini32` | ESP32 mini board in D1-mini form factor (diymore) | ESP-WROOM-32 | 1 | 4 MB |

Measured on one `d1mini32` board with esptool: chip ESP32-D0WD-V3 revision
v3.1, 40 MHz crystal, 4 MB flash, USB bridge CH9102.

### `d1mini32`

| Function | GPIO | Board label | Note |
|---|---|---|---|
| CAN TX | 17 | IO17 (D3) | always usable on this board |
| CAN RX | 16 | IO16 (D4) | always usable on this board |
| LED | 2 | IO2 (LED0) | on-board, active high (seen on the board, TC9123) |
| Recovery | 26 | IO26 (D0) | jumper to GND, internal pull-up; held from the reset until the BL starts (5 s) → BL (TC9145) |
| SPI SCK, MISO, MOSI | 18, 19, 23 | IO18 (D5), IO19 (D6), IO23 (D7) | the own pins of VSPI (no GPIO matrix); MISO with internal pull-up |
| Display CS | 5 | IO5 (D8) | the CS0 pin of VSPI; strapping pin, its pull-up keeps the display deselected during reset |
| Display D/C | 13 | IO13 (TCK) | inner row, below 3V3; a JTAG pin: no JTAG debugging with the display wired |
| Display backlight | 4 | IO4 | outer row; optional, unwired = full brightness ([display](modules/display.md)) |
| Display reset | – | – | not wired: the breakout resets the panel at power-on |
| SD card CS | 15 | IO15 (TD0) | kept free for the logger (M8); strapping pin (boot messages), internal pull-up |

- Every pin of this profile that needs a wire is on the inner pin rows: the
  D1-mini rows (white outline on the board) and TCK and TD0 below them. Two
  exceptions on the outer rows: the LED (GPIO2) is on the board, and the
  display backlight (GPIO4) is optional. The outer rows carry no supply pin.
- On a breadboard only one pin row per side can go down. On a standard
  breadboard the board covers the holes beside one of its rows; placed across
  the power-rail strip of a larger breadboard, both rows stay reachable (photo
  below). The recovery pin needs no wire while USB is connected.
- The recovery pin lives in the IDF bootloader: a board keeps the pin it was
  flashed with until `flash_all.py` writes a new one. A CAN update does not
  change it.
- GPIO16/17 are taken by PSRAM on WROVER modules: such a board needs other
  CAN pins in its profile.
- Board pictures (source: diymore) are in
  `data/20261015 ESP32 MiniBoards diymore/`:
  [pinout](../data/20261015%20ESP32%20MiniBoards%20diymore/Pinout.png) and
  [top and bottom view](../data/20261015%20ESP32%20MiniBoards%20diymore/Top%20and%20Bottom%20View.png).
  The GPIO numbers and labels in the table above are taken from the pinout.

![Pinout of the d1mini32 board](../data/20261015%20ESP32%20MiniBoards%20diymore/Pinout.png)

## Transceiver: TJA1051T/3

Termination: 120 Ω only at the two bus ends.

### On the Adafruit CAN Pal (tested setup)

The module adds a 5 V charge pump. Its Vcc is also the logic level of TX and
RX, so it runs from 3V3; the charge pump makes the 5 V for the bus side.

| CAN Pal | Connect to |
|---|---|
| Vcc | 3V3 |
| GND | GND |
| TX | `CANDIDATE_PIN_CAN_TX` (d1mini32: IO17) |
| RX | `CANDIDATE_PIN_CAN_RX` (d1mini32: IO16) |
| SLNT | open (normal mode) |
| Terminal H, GND, L | bus CAN_H, CAN_GND, CAN_L (D-Sub 9: pins 7, 3, 2) |

- TX to TX and RX to RX: the names are the transceiver's view.
- Termination switch ON when the node is a bus end.
- [Photo of the setup on a breadboard](../data/20261015%20ESP32%20MiniBoards%20diymore/ESP32%20Mini%20and%20Adafruit%20CAN%20Tranceiver%20TJA1051_3.png)

![Wiring of the d1mini32 with the Adafruit CAN Pal, top view](../data/20261015%20ESP32%20MiniBoards%20diymore/Wiring%20ESP32%20Mini%20and%20Adafruit%20CAN%20Pal.svg)

### Bare chip

VCC (pin 3) at 5 V and VIO (pin 5) at 3V3, each with 100 nF; TXD (1) to
`CANDIDATE_PIN_CAN_TX`, RXD (4) to `CANDIDATE_PIN_CAN_RX`, GND (2), S (8) to
GND for normal mode, CANH (7) and CANL (6) to the bus.
