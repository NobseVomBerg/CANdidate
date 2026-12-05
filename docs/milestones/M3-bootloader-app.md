# M3 – Bootloader app, boot chain, recovery

**Goal:** BL and FW live side by side in flash. The node switches between them
over CAN, and a damaged FW never starts.

**Needs:** M2. Read [architecture.md](../architecture.md) §1–§3, §6, §7 and
the 0x1F51 / 0x1F57 tables in [object-dictionary.md](../object-dictionary.md).

## Files

| Path | Content |
|---|---|
| `partitions.csv` | layout from architecture.md §3 |
| `bootloader_app/` | IDF project like `firmware/`: `CMakeLists.txt`, `sdkconfig.defaults`, `main/main.c` |
| `bootloader_app/od/candidate_bl.xdd`, `OD.c`, `OD.h` | BL OD (column BL, 0x1F50 still without function) |
| `bootloader_app/main/bl_control.c/.h` | 0x1F51, 0x1F56, 0x1F57, FW state detection, LED blinking |
| `firmware/main/app_update.c/.h` | 0x1F51 (stop → erase `otadata`, restart), 0x1F56 |
| `components/candidate_common/fwstate.c/.h` | shared: verify `ota_0`, read/write `fw_state`, `fw_crc` |
| `boards/d1mini32.defaults` | add factory-reset options (pin 27, 5 s, `OTA_DATA_ERASE`) |
| `tools/flash_all.py` | builds both apps and flashes bootloader, table, BL, FW, and sets `otadata` to `ota_0` |
| `bench/eds/candidate_bl.eds`, `bench/tests/04_bootloader.yaml` | EDS and system test |

## Steps

1. Both projects use `partitions.csv`; FW is built for `ota_0`, BL for
   `factory`. Both use the same IDF bootloader build (take it from
   `bootloader_app`).
2. BL start: if `otadata` selects `ota_0` but the BL is running, the IDF
   bootloader rejected the FW → `fw_state` = invalid, 0x1F57 = no valid
   program, emergency.
3. 0x1F51 in FW and BL as in the table. "Start" verifies with
   `esp_image_verify` before `esp_ota_set_boot_partition`.
4. BL LED: 2 Hz blink.
5. Recovery pin through `CONFIG_BOOTLOADER_FACTORY_RESET`.
6. `flash_all.py`: after flashing, the node must start the FW.

## Acceptance

- [ ] 0x1F51 = 0 in the FW → BL boots (boot-up with BL identity).
- [ ] 0x1F51 = 1 in the BL → FW boots. Both states survive a power cycle.
- [ ] Corrupt `ota_0` (overwrite 4 kB in the middle with esptool) → BL boots,
      0x1F57 reports "no valid program", 0x1F51 = 1 is refused.
- [ ] Recovery pin held 5 s at reset → BL boots.
- [ ] LSS and the persisted node-ID / bitrate work in the BL as in the FW.
- [ ] `04_bootloader` green in the Bench report.

## Unverified → check here

- The IDF bootloader verifies the SHA-256 on every start and falls back to
  `factory` (architecture.md §2). If not: stop and decide anew.
- One OTA slot next to `factory` is enough for the `esp_ota_*` API.
- The IDF bootloader still fits with `CONFIG_BOOTLOADER_FACTORY_RESET`: it is
  0x6530 of 0x7000 bytes without it (M1). If not, reduce its log level.
- Measure the time from reset to boot-up message for BL and FW and note it in
  architecture.md §2.
