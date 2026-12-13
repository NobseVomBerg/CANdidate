# M8 – Motion detector, displays and a value logger

**Goal:** three more modules on the rules of M7: a motion detector as a CiA
401 digital input, a display module with a choice of panels, and a value
logger that writes the values of a build to an SD card.

**Needs:** M7.

## motion

- PIR module with a 3.3 V output (e.g. HC-SR501) on a GPIO from the board
  profile (`CANDIDATE_MOTION_PIN`).
- 0x6000:01 bit 0 = motion. TPDO3 on change, with an inhibit time against
  bouncing. 0x2300:01 = hold time in ms.

## display

- One module; the panel is a Kconfig choice: SSD1306 or SH1106 (128×64,
  I2C, on the bus of M7), ST7789 (240×240, SPI), ILI9341 (240×320, SPI).
  The ILI9341 comes first: it is at hand (owner, 2026-12-13); the others
  follow when a panel is at hand.
- LVGL with `esp_lvgl_port` draws on every panel: one code path for all, at
  roughly 200–300 kB of flash. Partial draw buffers only, because the
  ESP-WROOM-32 has no PSRAM.
- Content: a status page (node-ID, bitrate, NMT state, FW version, last
  EMCY, values of the other modules of the build, found through the module
  mask) or four text lines written over SDO (0x2400:02 to :05).
  0x2400:01 selects the page, 0x2400:06 sets the brightness.
- A display task at priority 4 or lower, at most 5 updates per second. It
  reads the OD; other modules never call the display.
- `bus_spi` in `candidate_common` for the SPI panels and the SD card.

## logger

- Decision (owner, 2026-12-13): the SD card slot at hand becomes a value
  logger. One CSV line per period with the raw OD values, one file per start
  (`LOG00001.CSV` …), a header line with index:sub.
- SD card over SPI on the bus of the display (own CS pin), FAT through
  `esp_vfs_fat_sdspi_mount`. Some SD modules with a level shifter drive MISO
  all the time and cannot share the bus; such a card gets the second SPI
  host (verify in M8 with the slots at hand).
- 0x2600: :01 on/off, :02 period in ms, :03 state (logging, no card, card
  full, write error), :04 file number, :05 the last line written (a string,
  so a system test can check the content without taking the card out).
- 0x2601: up to 8 objects to log, each in the format of a PDO mapping entry;
  none mapped → all CiA 401 inputs of the build (0x6000, 0x6401, 0x6402).
- Time column: ms since start; date and time once the node has them
  (CANopen TIME, or SNTP of M9).
- A task at priority 4 or lower writes and flushes every few seconds, so a
  power cut loses only the last lines. A pulled card → EMCY and state "no
  card"; a card put back → a new file.

## Steps

1. Pins for the PIR, the SPI bus and the CS of the SD card from the inner
   pin rows (pinout in hardware.md), into the board profile and hardware.md.
2. `mod_motion`, setup `motion`, test cases TC93xx (Bench session).
3. `mod_display` with the ILI9341 first, setup `climate_tft`; the other
   panels when they are at hand.
4. `mod_logger` on the SPI bus of step 3, setups `climate_log` and
   `climate_tft_log` (display and card on one bus), test cases TC96xx
   (Bench session).
5. Module docs `motion.md`, `display.md` and `logger.md`.

## Acceptance

- [ ] Every module builds switched on and off; CI builds every setup.
- [ ] One motion gives one TPDO; no second one within the inhibit time.
- [ ] Each panel of the Kconfig choice shows the status page and the text
      lines written over SDO.
- [ ] Logger: one line per period with the values of the build; 0x2600:05
      equals the last line of the file read on a PC.
- [ ] Card pulled → EMCY, state "no card"; card put back → logging goes on
      in a new file.
- [ ] Display and logger run together (on one SPI bus, or the card on its
      own one).
- [ ] Heartbeat timing with all modules of a setup running is the same as
      without them.
- [ ] The free heap after start is logged and noted per setup.
