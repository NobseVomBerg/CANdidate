# Architecture

Decisions, with the reason for each. Unverified statements name the milestone
that tests them.

## 1. Two apps, stock IDF bootloader

| Part | Partition | Role |
|---|---|---|
| IDF second-stage bootloader | 0x1000 | unmodified; picks and verifies the app |
| BL app (`bootloader_app/`) | `factory` | CANopen bootloader: program download |
| FW app (`firmware/`) | `ota_0` or `ota_1` | CANopen application (CiA 401, LED) |

- The CANopen bootloader is an ordinary ESP-IDF app. The IDF bootloader is too
  small for a CANopen stack (limit 0x8000 bytes at the default table offset).
- Base: ESP-IDF **v6.1.1** with the `esp_twai` driver API (component
  `esp_driver_twai`, headers `esp_twai.h` and `esp_twai_onchip.h`).
- CANopenNode v4 is a git submodule of the fork
  `github.com/NobseVomBerg/CANopenNode`, branch `fix-tx-overflow-latch`
  (master plus one fix, reported upstream). Changes go into the fork as
  commits, never as local edits in the submodule.

## 2. Boot chain and image check

The FW starts only if its checksum is correct; otherwise the node stays in the
BL. The stock IDF bootloader checks the image that `otadata` selects and falls
back to `factory`. App rollback returns a FW that does not confirm itself to
the previous FW, or to the BL if there is none. Details, measurements and the
rejected alternative: [boot-update.md](boot-update.md).

## 3. Flash layout (4 MB flash)

```
# Name    Type  SubType  Offset    Size
nvs       data  nvs      0x9000    0x4000
otadata   data  ota      0xD000    0x2000
factory   app   factory  0x10000   0x80000    # BL app
ota_0     app   ota_0    0x90000   0x180000   # FW, slot 0
ota_1     app   ota_1    0x210000  0x180000   # FW, slot 1
fctry     data  nvs      0x390000  0x6000     # factory data
```

One `partitions.csv` in the repo root, used by both apps.

- `idf.py flash` would write an app into `factory`; flashing is done only by
  `tools/flash_all.py` with explicit offsets. It writes the FW into `ota_0`
  and erases the first sector of `ota_1`.
- Two FW slots of the same size (M9 part 1, BL 0.5.0, FW 0.6.0): a download
  goes into the slot that is not the FW slot, so the current FW stays until
  the new image is checked, and a FW that does not confirm itself falls back
  to the previous one ([boot-update.md](boot-update.md)). The layout came
  with one flash over USB per node; nvs, otadata, `factory` and `ota_0` kept
  their offsets.
- Not a partition: the self-test copy of the FW image at 0x3A0000 (up to
  0x60000 bytes), written by `flash_all.py --selftest`.
- The build checks each app image against its own partition: the BL against
  `factory` (512 kB), the FW against `ota_0` (1.5 MB, the size of both
  slots). `components/candidate_common/project_include.cmake` replaces the IDF
  check, which compares every app with the smallest app partition and only
  warns while one of them is large enough (M7).
- The IDF bootloader with the recovery and rollback options is 0x6b60 of
  0x7000 bytes (4 % free). If an IDF update makes it grow, lower `CONFIG_BOOTLOADER_LOG_LEVEL`.

## 4. Persistent data

NVS, accessed only through `components/candidate_common` (same code and schema
in BL and FW). Keys, defaults and rules: [persistence.md](persistence.md).

## 5. CAN port (`components/co_port_esp32`)

One driver file implements CANopenNode's `CO_driver` interface on `esp_twai`;
reception goes through a queue and a dispatch task. Driver calls, tasks,
bus-off and TX overflow: [can-port.md](can-port.md).

## 6. Update flow (CiA 302-3)

The BL takes the unchanged IDF app image on 0x1F50:01 into the slot that is
not the FW slot, checks it and makes it the FW slot; the start selects the old
slot as rollback target, then the new one. An aborted or refused download
leaves the old FW. Flash Encryption and Secure Boot stay disabled (they burn
eFuses for good). Steps, timing and the image pipeline:
[boot-update.md](boot-update.md).

## 7. Recovery

Holding the recovery pin for 5 s after reset erases `otadata` → BL, with the
NVS kept. Details: [boot-update.md](boot-update.md).

## 8. Node-ID, bitrate, LSS

- Defaults: node-ID 0x10, 500 kbit/s.
- LSS slave (CANopenNode `CO_LSSslave`, including fastscan) runs in BL and FW.
  "Store configuration" writes `node_id` and `bitrate` to persistence; a
  bitrate switch reconfigures the TWAI node.
- The LSS address is 0x1018 (see [object-dictionary.md](object-dictionary.md)).
- Pending node-ID and bitrate are static variables in `co_app.c`, loaded from
  persistence once at start; LSS changes them, NMT reset communication makes
  them active. Node-ID 0xFF (unconfigured) means no boot-up; the node answers
  LSS and fastscan, and leaving the LSS state with a valid node-ID resets the
  communication by itself.
- Bit timing: "configure" sets the pending bitrate, "activate" (in
  `co_lss.c`) silences the node, waits the switch delay, restarts the
  communication at the new bitrate, waits the delay again, then sends the
  boot-up. The new bitrate stays active until restart unless stored.
- Bitrates `twai_new_node_onchip` accepts on the ESP32 (self test step 8):
  1000, 800, 500, 250, 125, 50, 20 kbit/s. 10 kbit/s is rejected
  ("bitrate can't achieve"); the LSS bit rate check refuses it.

## 9. Optional modules (M7 to M9)

- Sensors, displays, WiFi and the like are modules: one component
  `components/mod_<name>/` each, switched on by a setup file
  `setups/<name>.defaults`. The default build has none and stays the
  reference node. A setup builds in a folder of its own with the OD made for
  it. Rules and list: [modules/README.md](modules/README.md).
- Only the FW takes modules; the BL stays the small CAN rescue app.
- Each setup gets its own OD and EDS (base XDD plus module fragments);
  0x2000:05 lists the modules of a build, 0x1021 carries its EDS.
- Shared buses (I2C, SPI) are FW-only components (`components/bus_<name>`),
  compiled only for a setup whose modules use them, so the BL and the
  reference FW keep their images. The CANopen tasks of the FW run on core 1
  ([can-port.md](can-port.md)), module tasks below their priority, WiFi on
  core 0.
