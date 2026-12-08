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
| `CANDIDATE_HW_VARIANT` | default for `hw_variant` (u16) | – |

- The symbols are defined once in `components/candidate_common/Kconfig`.
- A board profile is a file `boards/<name>.defaults` with these symbols plus
  the bootloader options that repeat a pin
  (`CONFIG_BOOTLOADER_NUM_PIN_FACTORY_RESET`) and the flash size.
- Both apps build with `idf.py -D BOARD=<name> build`; the shared
  `cmake/candidate.cmake` appends the board file to `SDKCONFIG_DEFAULTS`.
  Default board: `d1mini32`.
- `sdkconfig` in each app folder is generated (not in git) and keeps the
  values it already has: a changed board file or another `BOARD` does not
  reach it. After such a change delete `bootloader_app/sdkconfig` and
  `firmware/sdkconfig` (self test: `build_selftest/sdkconfig`) before building.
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
| LED | 2 | IO2 (LED0) | on-board, polarity: verify in M1 (needs a look at the board) |
| Recovery | 26 | IO26 (D0) | jumper to GND, internal pull-up; hold 5 s at reset → BL (not yet tried on the board) |

- Every pin of this profile that needs a wire is on the inner pin rows, the
  D1-mini rows (white outline on the board); the LED (GPIO2, outer row) is on
  the board, and the outer rows carry no supply pin. Until 2026-12-08 the
  recovery pin was GPIO27 on the outer row.
- On a breadboard only one row per side can go down, and the board covers the
  holes beside one of them. Keep the side with TX, RX, GND and 5 V free; 3V3
  for the transceiver's VIO comes out on a wire laid under the board before
  it goes in. The recovery pin needs no wire while USB is connected.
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

| TJA1051T/3 pin | Connect to |
|---|---|
| 1 TXD | `CANDIDATE_PIN_CAN_TX` |
| 2 GND | GND |
| 3 VCC | 5 V |
| 4 RXD | `CANDIDATE_PIN_CAN_RX` |
| 5 VIO | 3V3 |
| 6 CANL | bus |
| 7 CANH | bus |
| 8 S | GND (normal mode) |

- Decoupling: 100 nF at VCC and at VIO.
- Termination: 120 Ω only at the two bus ends.
