# CANdidate documentation

CANdidate is an ESP32 CANopen reference node: a bootloader app (BL) and a
firmware app (FW) that can be updated over CAN (CiA 302-3) and tested with
[CANopen Bench](https://github.com/NobseVomBerg/CANopen-Bench).

These files are the build plan. They are written so that the project can be
recreated from them: read only what the task needs.

## Reading order

| File | Content | Read when |
|---|---|---|
| [architecture.md](architecture.md) | All design decisions: boot chain, flash layout, update flow, recovery, LSS; persistence and CAN port in short | always first |
| [boot-update.md](boot-update.md) | Boot chain, image check, app rollback, update flow with two FW slots, recovery | touching the BL, the FW start or the update |
| [persistence.md](persistence.md) | NVS keys, defaults, stored OD block, factory data | touching stored data |
| [can-port.md](can-port.md) | Driver on `esp_twai`: calls, tasks, bus-off, TX overflow | touching the CAN driver |
| [hardware.md](hardware.md) | Boards, pin profiles, transceiver wiring | touching pins or adding a board |
| [object-dictionary.md](object-dictionary.md) | OD of BL and FW, identity, OD tooling | touching an OD or EDS |
| [versioning.md](versioning.md) | BL, FW and project versions, when to raise them, tags | changing a version, tagging |
| [testing.md](testing.md) | Test levels, system tests with CANopen Bench | writing or running tests |
| [milestones/](milestones/) | One file per milestone: goal, files, steps, acceptance | working on that milestone |
| [modules/](modules/README.md) | The module system and one file per optional module (sensor, display, WiFi …) | adding or using a module |

## Milestones

| | Content | Status |
|---|---|---|
| [M0](milestones/M0-toolchain-hardware.md) | Toolchain, hardware check, raw CAN frames | done (bus check moved to M1) |
| [M1](milestones/M1-can-port.md) | CANopenNode port, board profiles, persistence | self test done; on the bus boot-up, heartbeat, SDO and LED polarity ok; bus-off by a short open |
| [M2](milestones/M2-firmware-od.md) | FW object dictionary, LED, PDO, LSS, EDS in the Bench | done |
| [M3](milestones/M3-bootloader-app.md) | Partitions, BL app, boot chain with image check, recovery | done |
| [M4](milestones/M4-program-download.md) | Program download in the BL, reference update script | done |
| [M5](milestones/M5-bench-integration.md) | Bench plugin (SWDL), object panels, system tests | done (2026-12-14): plugin 0.4.0, 34 system test cases; the 31 automated ones pass in one report on a real bus |
| [M6](milestones/M6-template.md) | Store/restore, fault injection, factory data, rollback, CI, README | done; the first module (block F) moved to M7 |
| [M7](milestones/M7-module-system.md) | Module system (setups, OD per setup, shared buses), first module: temperature and air pressure (BMP085) | in progress: steps 1–5 done (setups, size check, module mask, OD per setup, CANopen on core 1) |
| [M8](milestones/M8-display-motion.md) | Modules: motion detector, displays, value logger on SD card | in progress: display module with the ILI9341 built (setup `tft`, FW 1.2.0), on the board open |
| [M9](milestones/M9-wifi-ota.md) | Part 1: second FW slot. Part 2: WiFi module, OTA over WiFi, signed images | part 1 done (2026-12-14); part 2 planned |

Set the status to `in progress` / `done` in the same change that does the work.

## Rules for these files

- **One place per fact.** Decisions live in `architecture.md`, pins in
  `hardware.md`, objects in `object-dictionary.md`. Milestone files link
  there and do not repeat it.
- **Small files.** About 100 lines each. Split before a file grows past
  150 lines.
- **Mark what is unverified.** "Verify in Mx" means the statement comes from
  documentation or memory, not from a test on the board. Remove the mark when
  the milestone has tested it, or correct the statement.
- **Update with the code.** A change that alters behaviour described here
  changes the doc in the same commit.
- **Language.** Code and docs are English. The root `README.md` carries a
  short German summary.
