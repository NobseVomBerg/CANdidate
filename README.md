# CANdidate

[![Build](https://github.com/NobseVomBerg/CANdidate/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/NobseVomBerg/CANdidate/actions/workflows/build.yml)
[![Tests](https://github.com/NobseVomBerg/CANdidate/actions/workflows/tests.yml/badge.svg?branch=main)](https://github.com/NobseVomBerg/CANdidate/actions/workflows/tests.yml)
[![Release](https://img.shields.io/github/v/release/NobseVomBerg/CANdidate)](https://github.com/NobseVomBerg/CANdidate/releases/latest)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v6.1.1-red.svg)](https://github.com/espressif/esp-idf/releases/tag/v6.1.1)
[![Platform](https://img.shields.io/badge/Platform-ESP32-blue.svg)](docs/hardware.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

ESP32 CANopen reference node for
[CANopen Bench](https://github.com/NobseVomBerg/CANopen-Bench): a CANopen
bootloader and a small CiA 401 firmware that is updated over CAN (CiA 302-3),
addressed by LSS and built to be a template for own devices.

**Status:** in development (bootloader 0.4.0, firmware 0.5.0). Both apps run
on the board and pass an on-board self test without a CAN bus: CANopen
communication, LED by SDO and PDO, LSS, switching between firmware and
bootloader, program download by SDO block transfer, refusal of a wrong or
damaged firmware image, rollback of a firmware that does not come up,
store / restore of parameters, fault injection
(emergency, heartbeat pause, SDO delay, bus-off). A CANopen Bench plugin
(`bench/plugin/`) brings EDS files, panels, the firmware download and system
tests. On a real bus (ESP32 mini board with the Adafruit CAN Pal, IXXAT
USB-to-CAN V2) all 33 of its system tests pass, and the update script
`tools/update.py` updates the firmware over it. Progress per milestone is in
[docs/](docs/README.md).

## Kurzbeschreibung (Deutsch)

<img src="data/20261015%20ESP32%20MiniBoards%20diymore/Wiring%20ESP32%20Mini%20and%20Adafruit%20CAN%20Pal.svg" align="right" width="40%" alt="Wiring, top view: ESP32 mini board (d1mini32) with the Adafruit CAN Pal">

CANdidate ist ein CANopen-Referenzknoten auf ESP32-Basis. Er besteht aus einem
CANopen-Bootloader und einer kleinen Firmware (CiA 401, eine LED). Die Firmware
lässt sich über CAN aktualisieren (CiA 302-3) und startet nur mit gültiger
Prüfsumme. Node-ID und Bitrate werden per LSS eingestellt. Das Projekt dient
als Testgerät für die CANopen Bench und als Vorlage für eigene Geräte.

<br clear="right">

## What it does and will do

- CANopenNode v4 on ESP-IDF with the `esp_twai` driver
- Bootloader app and firmware app in separate partitions, image check on
  every start, recovery jumper
- Program download by SDO block transfer (0x1F50, 0x1F51, 0x1F56, 0x1F57)
- LSS, persistent node-ID / bitrate / application data in NVS
- Board profiles: pins and features are configuration, not code
- EDS files, object panels, download plugin and system tests for CANopen Bench

## Quick start

You need the `d1mini32` board, the Adafruit CAN Pal, a CAN adapter supported
by python-can (tested: IXXAT USB-to-CAN V2) and this repository with its
submodule:

```
git clone --recursive https://github.com/NobseVomBerg/CANdidate
cd CANdidate
```

1. **Wire** the board and the CAN Pal as in the picture above. Table,
   termination and a photo:
   [docs/hardware.md](docs/hardware.md#on-the-adafruit-can-pal-tested-setup).
2. **Flash** both apps over USB, in an activated ESP-IDF v6.1.1 environment
   (installation: [M0](docs/milestones/M0-toolchain-hardware.md)):

   ```
   python tools/flash_all.py --port <port>
   ```

   The node starts the firmware with node-ID 0x10 at 500 kbit/s (LSS changes
   both) and sends its heartbeat on 0x710 once a second.
3. **Update** the firmware over CAN, without ESP-IDF. The image comes from
   `firmware/build/` or, as `candidate_fw_<version>_d1mini32.bin`, from the
   [latest release](https://github.com/NobseVomBerg/CANdidate/releases/latest):

   ```
   pip install -r tools/requirements.txt
   python tools/update.py --interface ixxat --channel 0 --node 0x10 firmware/build/candidate_fw.bin
   ```

   `--interface` takes any python-can interface (`pcan`, `socketcan`, …). A
   program that holds the adapter, such as CANopen Bench, must release it
   first. The steps of an update: [architecture.md](docs/architecture.md) §6.

To test the node with CANopen Bench, set up the plugin as in
[bench/README.md](bench/README.md).

## Documentation

Start at [docs/README.md](docs/README.md): architecture, hardware, object
dictionaries, testing and one file per milestone.

## License

[MIT](LICENSE). CANopenNode (`components/CANopenNode`, a git submodule) is
licensed separately under Apache 2.0.
