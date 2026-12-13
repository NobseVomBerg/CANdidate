# M8 – Motion detector and displays

**Goal:** two more modules on the rules of M7: a motion detector as a CiA 401
digital input, and a display module with a choice of panels.

**Needs:** M7.

## motion

- PIR module with a 3.3 V output (e.g. HC-SR501) on a GPIO from the board
  profile (`CANDIDATE_MOTION_PIN`).
- 0x6000:01 bit 0 = motion. TPDO3 on change, with an inhibit time against
  bouncing. 0x2300:01 = hold time in ms.

## display

- One module; the panel is a Kconfig choice: SSD1306 or SH1106 (128×64,
  I2C, on the bus of M7), ST7789 (240×240, SPI), ILI9341 (240×320, SPI).
- LVGL with `esp_lvgl_port` draws on every panel: one code path for all, at
  roughly 200–300 kB of flash. Partial draw buffers only, because the
  ESP-WROOM-32 has no PSRAM.
- Content: a status page (node-ID, bitrate, NMT state, FW version, last
  EMCY, values of the other modules of the build, found through the module
  mask) or four text lines written over SDO (0x2400:02 to :05).
  0x2400:01 selects the page, 0x2400:06 sets the brightness.
- A display task at priority 4 or lower, at most 5 updates per second. It
  reads the OD; other modules never call the display.
- `bus_spi` in `candidate_common` for the SPI panels.

## Steps

1. Pins for the PIR and the SPI bus from the inner pin rows (pinout in
   hardware.md), into the board profile and hardware.md.
2. `mod_motion`, setup `motion`, test cases TC93xx (Bench session).
3. `mod_display` with the SSD1306 first, setup `climate_oled`; then the SPI
   panels.
4. Module docs `motion.md` and `display.md`.

## Acceptance

- [ ] Both modules build switched on and off; CI builds every setup.
- [ ] One motion gives one TPDO; no second one within the inhibit time.
- [ ] Each panel of the Kconfig choice shows the status page and the text
      lines written over SDO.
- [ ] Heartbeat timing with all modules of a setup running is the same as
      without them.
- [ ] The free heap after start is logged and noted per setup.
