# Changelog

One section per project version (git tag). Each names the bootloader (BL) and
firmware (FW) version it contains. The rules are in
[docs/versioning.md](docs/versioning.md).

## 1.0.0 — 2026-12-14

BL 1.0.0, FW 1.0.0. Milestones M5 and M9 part 1; M1 to M6 are done. The CANopen
Bench plugin `cob-candidate` 0.5.0 (in `bench/plugin`) needs `canopen-bench`
1.0.206 or later.

Tested on a real bus (Adafruit CAN Pal, IXXAT USB-to-CAN V2, 500 kbit/s): the
31 automated system test cases of CANopen Bench pass in one report; the
on-board self test (47 steps, `SELFTEST PASS`) and the host tests (157) pass.

- Two firmware slots: a download goes into the slot that does not hold the
  current firmware, so that firmware stays until the new image is checked and
  still starts after an aborted or refused download. A firmware that does not
  confirm itself falls back to the previous one, which reports the rollback
  (EMCY 0x6200, error bit 0x41, info = the CRC of the rolled-back image)
- New flash layout: `ota_0` and `ota_1` with 1.5 MB each, `fctry` at
  0x390000. A node needs one flash over USB with `tools/flash_all.py`; nvs
  keeps node-ID, bitrate and saved parameters, the factory data must be
  written again
- 0x1F56 in the firmware is the CRC-32 of its own slot. The download sequence
  of `tools/update.py` and of the Bench plugin compares it with the file after
  the start, so a rollback shows as a failed update
- CANopen Bench plugin `cob-candidate`: the EDS of both apps, object panels
  with named command values, the firmware download, 34 system test cases
  (TC9101–TC9164) and a demo mode. `tools/update.py` runs the same download
  sequence over python-canopen
- Plugin test step `candidate.wait_app`: waits until 0x1018:02 answers the
  product code of an app. TC9103, TC9104 and TC9107 use it after the start
  instead of waiting for a boot-up, which an earlier boot-up of the
  bootloader could answer
- First tests on a real bus: boot-up, heartbeat, SDO, LED, LSS, program
  download (also with the bus pulled during a transfer), store / restore,
  fault injection, recovery pin (NVS kept)
- d1mini32: the recovery pin is GPIO26 on the inner pin row
- The three test cases that need an operator (TC9123, TC9145, TC9146) run
  only when a change touches what they check
- Docs: README quick start (wire, flash, update), boot chain and update in
  `docs/boot-update.md`, plans for optional modules (M7, M8) and for WiFi
  with OTA and signed images (M9 part 2)

## 0.6.0 — 2026-12-06

BL 0.4.0, FW 0.5.0. Milestone M6, block D.

Tested with the on-board self test (42 steps, `SELFTEST PASS`) and the host
tests (33 tests). Not tested on a real bus yet.

- App rollback: a firmware started by the bootloader app stays pending until
  its CANopen stack runs. One that is still unconfirmed 10 s after its start
  restarts, and the IDF bootloader returns to the bootloader app, which
  reports it like a rejected image (EMCY 0x6200, 0x1F57 = 0x02)
- Rollback needs the IDF bootloader and the bootloader app of this release;
  only `tools/flash_all.py` writes them. The program download over CAN
  replaces only the firmware
- A firmware older than 0.5.0 does not confirm itself: started by this
  bootloader app, it is rolled back at its next reset (from the ESP-IDF code,
  not tried)
- The firmware image is 30 kB larger: confirming pulls in the image check of
  ESP-IDF
- Fixed: the SDO delay of the fault injection could end one tick early
- Docs: persistence and CAN port in files of their own
- Host tests: the C test skips itself where only a cross compiler is found

## 0.5.0 — 2026-12-05

BL 0.3.0, FW 0.4.0. Milestone M6, blocks A, B, C and E.

Tested with the on-board self test (40 steps, `SELFTEST PASS`) and the host
tests (33 tests). Not tested on a real bus yet.

- Store / restore in both apps: 0x1010 saves the communication parameters,
  0x1011 erases all stored settings
- Firmware: fault injection in record 0x2100 (emergency, heartbeat pause, SDO
  delay, bus-off)
- Fixed: the emergency for a bus-off was lost; it is now sent after the
  recovery
- Factory data: `tools/make_fctry.py` and `flash_all.py --fctry` (hardware
  variant, serial number)
- Host tests in `tests/`: `tools/update.py` against a simulated node, facts
  that live in more than one file, `version_parse()`
- Fixed in `tools/update.py`: a missing boot-up ended in a traceback
- CI on GitHub: build of both apps for every board profile, host tests

## 0.4.0 — 2026-12-05

BL 0.2.0, FW 0.3.0. Milestones M0 to M4.

Tested with the on-board self test only (TWAI loopback, no transceiver): 33
steps, `SELFTEST PASS`. Not tested on a real bus yet.

- CANopenNode v4 port on the ESP-IDF v6.1.1 `esp_twai` driver, board profiles
  (`d1mini32`), persistence in NVS
- Firmware app: CiA 401 with one LED (0x6200:01 by SDO and RPDO1), device info
  0x2000, LSS including fastscan and bit timing
- Bootloader app in `factory`, firmware in `ota_0`; the IDF bootloader checks
  the selected image on every start and falls back to the bootloader app
- Program download in the bootloader: 0x1F50 by SDO block or segmented
  transfer, 0x1F51 program control, 0x1F56 CRC-32, 0x1F57 flash status; a wrong
  or damaged image is refused
- Tools: `flash_all.py`, `update.py` (written, not run on a bus), `od_export.py`,
  `serial_log.py`; EDS files for both apps in `bench/eds/`

## 0.0.1 — 2026-12-05

BL 0.0.1, FW 0.0.1 (no code yet).

Planning state:

- Build plan in `docs/`: architecture, hardware and board profiles, object
  dictionaries, testing, versioning, milestones M0–M6, module template
- Board pictures for the `d1mini32` profile
- Agent setup: `CLAUDE.md`, `.claude/`, nanobot skills in
  `tools/nanobot-skills/`
