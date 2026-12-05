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
- Optional later (M6): app rollback, so that a FW that boots but never becomes
  operational is replaced by the BL. **Verify** that it works with one OTA slot.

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
  (`factory`, 512 kB), also the FW that lives in the 2 MB slot.
- The IDF bootloader with the recovery option is 0x6b10 of 0x7000 bytes (4 %
  free). If an IDF update makes it grow, lower `CONFIG_BOOTLOADER_LOG_LEVEL`.

## 4. Persistent data

NVS, accessed only through `components/candidate_common` (same code and schema
in BL and FW).

| Partition / namespace | Key | Type | Default | Written by |
|---|---|---|---|---|
| `fctry` / `fct` | `hw_variant` | u16 | board profile | production flash |
| `fctry` / `fct` | `serial` | u32 | low 32 bits of base MAC | production flash |
| `nvs` / `cfg` | `schema` | u8 | 1 | first start |
| `nvs` / `cfg` | `node_id` | u8 | 0x10 | LSS store |
| `nvs` / `cfg` | `bitrate` | u16 (kbit/s) | 500 | LSS store |
| `nvs` / `cfg` | `led_state` | u8 | 0 | FW, on change |
| `nvs` / `cfg` | `od_fw`, `od_bl` | blob | none | 0x1010 "save" of that app |
| `nvs` / `upd` | `fw_crc` | u32 | 0 | BL, after download |
| `nvs` / `upd` | `fw_state` | u8 | 0 = none | BL (1 = valid, 2 = invalid) |

- A missing `fctry` partition or key is not an error: the default applies.
  `tools/make_fctry.py` builds the image, `flash_all.py --fctry` writes it.
- `od_fw` / `od_bl`: the `OD_PERSIST_COMM` structure of the app behind a
  header (layout number, length). The layout number is a CRC-32 of the
  structure definition, written by `tools/od_export.py`; a block with another
  layout or length is ignored. It is loaded before anything else writes OD
  values.
- 0x1011 "load" erases the whole namespace `cfg`, not `upd` and not `fctry`.
- BL and FW version are not stored. They are read from the image headers
  (`esp_app_desc_t`) of `factory` and `ota_0`.
- `led_state` is written at most once per 2 s after the last change (flash
  wear). The FW restores it at start.
- A schema change increments `schema` and adds a migration step.

## 5. CAN port (`components/co_port_esp32`)

- One driver file implements CANopenNode's `CO_driver` interface on `esp_twai`.
- RX: the driver callback only copies the frame into a queue; a task
  dispatches to CANopenNode. Reason: `CONFIG_TWAI_ISR_CACHE_SAFE` keeps
  reception alive during flash writes, and then callback code and data must be
  in internal RAM.
- Driver calls (checked against the v6.1.1 headers): `twai_new_node_onchip`,
  `twai_node_register_event_callbacks` (`on_rx_done`, `on_state_change`,
  `on_error`, `on_tx_done`), `twai_node_receive_from_isr` (only inside
  `on_rx_done`), `twai_node_transmit`, `twai_node_recover`,
  `twai_node_reconfig_timing`.
- `twai_node_transmit` queues the frame by pointer: frame and data must stay
  valid until `on_tx_done`, which is also called for a failed frame.
- Measured in M1: no frame is lost while NVS is written (200 of 200).
- Tasks: mainline (`CO_process`, 1 ms tick source), realtime 1 ms
  (SYNC/RPDO/TPDO), RX dispatch.
- Bus-off: the driver starts the recovery at once. The stack is told about
  the bus-off only when the node is active again, because no frame can leave
  before: EMCY 0x8140, then EMCY 0x0000. The communication error switches the
  node to pre-operational; the master starts it again. Verified in the self
  test with a provoked bus-off (0x2100:04), not yet on a real bus.
- TX overflow is cleared as in the fork's fix (not only when an error counter
  changes).
- Pins, bitrate and node-ID never come from constants in code: pins from the
  board profile ([hardware.md](hardware.md)), bitrate and node-ID from
  persistence.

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
  1007 ms at a 1000 ms period).
- A download starts with or without a preceding clear (0x1F51 = 3).
- Image pipeline in the BL: header check → transform → flash write. The
  transform stage is empty. It is the place for decryption in proprietary
  devices; the protocol does not change.
- Flash Encryption and Secure Boot stay disabled (they burn eFuses for good).
- CiA 710 (generic bootloader) was not available when this was written.

## 7. Recovery

`CONFIG_BOOTLOADER_FACTORY_RESET` with `OTA_DATA_ERASE`: holding the recovery
pin for 5 s after reset erases `otadata` → BL. The pin is part of the board
profile; a board without it disables the option.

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
