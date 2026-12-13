# Architecture

Decisions, with the reason for each. Unverified statements name the milestone
that tests them.

## 1. Two apps, stock IDF bootloader

| Part | Partition | Role |
|---|---|---|
| IDF second-stage bootloader | 0x1000 | unmodified; picks and verifies the app |
| BL app (`bootloader_app/`) | `factory` | CANopen bootloader: program download |
| FW app (`firmware/`) | `ota_0` | CANopen application (CiA 401, LED) |

- The CANopen bootloader is an ordinary ESP-IDF app. The IDF bootloader is too
  small for a CANopen stack (limit 0x8000 bytes at the default table offset).
- Base: ESP-IDF **v6.1.1** with the `esp_twai` driver API (component
  `esp_driver_twai`, headers `esp_twai.h` and `esp_twai_onchip.h`).
- CANopenNode v4 is a git submodule of the fork
  `github.com/NobseVomBerg/CANopenNode`, branch `fix-tx-overflow-latch`
  (master plus one fix, reported upstream). Changes go into the fork as
  commits, never as local edits in the submodule.

## 2. Boot chain and image check

Requirement: the FW starts only if its checksum is correct; otherwise the node
stays in the BL.

- Every ESP-IDF app image ends with a SHA-256 hash, appended by the build.
- The IDF bootloader verifies the selected image on every start and falls back
  to `factory` if the check fails (verified in M3, see below).
  `CONFIG_BOOTLOADER_SKIP_VALIDATE_*` options stay off.
- `otadata` selects the app: erased → `factory` (BL), valid entry → `ota_0`.
- If the BL runs although `otadata` selects `ota_0`, the IDF bootloader has
  rejected the FW: the BL reports it (emergency 0x6200, 0x1F57 = 0x02) and
  refuses to start the FW until a new image is loaded or the FW is cleared.
- The BL app additionally verifies the image after a download and before it
  selects `ota_0`, and reports the result in 0x1F57.
- Rejected alternative: BL app runs on every start and chain-loads the FW. It
  needs custom code in the IDF bootloader and a second reset.
- App rollback (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`): a FW that the BL
  started is "pending" until it confirms itself, which it does when its
  CANopen stack runs. A pending FW that resets, or is still unconfirmed 10 s
  after its start and therefore restarts, is marked "aborted". The IDF
  bootloader then has no valid selection and starts the BL, which treats the
  FW like a rejected image. It works with one OTA slot (self test steps 41
  and 42). A power cycle before the confirmation of a first start also rolls
  back. An image selected by `flash_all.py` has no state and is never rolled
  back. A FW older than 0.5.0 never confirms itself: started by BL 0.4.0 or
  later, it is rolled back at its next reset (from the IDF code; verify in
  M5). Confirming pulls in the image check of IDF: the FW image grew by 30 kB.

Measured (M3, d1mini32, normal builds): `co_app: running` after 410 ms in the
BL and 312 ms in the FW (device log time, plus about 60 ms ROM time).
Fallback verified on the board: a corrupted, selected ota_0 is refused by the
IDF bootloader (`OTA app partition slot 0 is not bootable`) and `factory`
starts.

## 3. Flash layout (4 MB flash)

```
# Name    Type  SubType  Offset    Size
nvs       data  nvs      0x9000    0x4000
otadata   data  ota      0xD000    0x2000
factory   app   factory  0x10000   0x80000    # BL app
ota_0     app   ota_0    0x90000   0x200000   # FW app
fctry     data  nvs      0x290000  0x6000     # factory data
```

One `partitions.csv` in the repo root, used by both apps.

- `idf.py flash` would write an app into `factory`; flashing is done only by
  `tools/flash_all.py` with explicit offsets.
- The build's size check compares every app with the smallest app partition
  (`factory`, 512 kB), also the FW that lives in the 2 MB slot. Modules will
  outgrow that: M7 checks the FW against its own slot.
- Planned before the 1.0.0 tag: a second FW slot (layout and rules in
  [M9](milestones/M9-wifi-ota.md) part 1, decided 2026-12-13).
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

1. FW gets 0x1F51:01 = 0 (stop): erases `otadata`, restarts → BL runs.
2. BL receives the unchanged IDF app image by SDO block transfer on 0x1F50:01.
   It checks image magic and project name in the first block, then writes with
   `esp_ota_write` to `ota_0`.
3. After the last segment `esp_ota_end` verifies the image. The BL stores
   `fw_crc` (CRC-32 of the image) and `fw_state` and updates 0x1F56 and 0x1F57.
4. 0x1F51:01 = 1 (start): BL sets the boot partition to `ota_0` and restarts.

- `esp_ota_begin` runs with `OTA_WITH_SEQUENTIAL_WRITES`: erasing the whole
  partition at once could exceed the SDO timeout.
- An aborted transfer leaves `otadata` erased, so the node stays in the BL.
- Measured in the loopback self test (500 kbit/s, 258528-byte image, block
  transfer): 12.0 s, 21 kB/s; the heartbeat stays regular (largest gap
  1007 ms at a 1000 ms period). Segmented, as CANopen Bench sends it: 270224
  bytes in 41.1 s, 6.6 kB/s. The BL answers the last request after the image
  check, 112 ms for that image.
- Measured on a real bus (IXXAT USB-to-CAN V2, 500 kbit/s, 256624-byte
  image): a whole run of `tools/update.py` takes about 16 s, the switch to the
  BL, the block transfer, the image check and the start included.
- A download starts with or without a preceding clear (0x1F51 = 3).
- Image pipeline in the BL: header check → transform → flash write. The
  transform stage is empty. It is the place for decryption in proprietary
  devices; the protocol does not change.
- Flash Encryption and Secure Boot stay disabled (they burn eFuses for good).
  Signed images without Secure Boot are planned as a build option
  ([M9](milestones/M9-wifi-ota.md)).
- CiA 710 (generic bootloader) was not available when this was written.

## 7. Recovery

`CONFIG_BOOTLOADER_FACTORY_RESET` with `OTA_DATA_ERASE`: holding the recovery
pin for 5 s after reset erases `otadata` → BL. No data partition is erased
(`CONFIG_BOOTLOADER_DATA_FACTORY_RESET` is empty), so `nvs` keeps node-ID,
bitrate, saved parameters and the FW CRC (checked on a real bus, M3). While
the pin stays on GND, every reset ends in the BL again (the FW start of the
BL included) and comes 5 s later. The pin is part of the board profile; a
board without it disables the option. It is meant for a node without USB
access: over USB, `flash_all.py --boot bl` erases `otadata` the same way.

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

## 9. Optional modules (planned, M7 to M9)

- Sensors, displays, WiFi and the like are modules: one component
  `components/mod_<name>/` each, switched on by a setup file
  `setups/<name>.defaults`. The default build has none and stays the
  reference node. Rules and list: [modules/README.md](modules/README.md).
- Only the FW takes modules; the BL stays the small CAN rescue app.
- Each setup gets its own OD and EDS (base XDD plus module fragments);
  0x2000:05 lists the modules of a build, 0x1021 carries its EDS.
- Shared buses (I2C, SPI) belong to `candidate_common`. The CANopen tasks run
  on core 1, module tasks below their priority, WiFi on core 0.
