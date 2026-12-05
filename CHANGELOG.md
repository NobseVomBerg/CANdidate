# Changelog

One section per project version (git tag). Each names the bootloader (BL) and
firmware (FW) version it contains. The rules are in
[docs/versioning.md](docs/versioning.md).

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
