# M4 – Program download in the bootloader

**Goal:** the BL receives a FW image by SDO block transfer, writes it to
`ota_0`, checks it and starts it. A reference script does the whole update.

**Needs:** M3. Read [architecture.md](../architecture.md) §6 and the
0x1F5x tables in [object-dictionary.md](../object-dictionary.md).

## Files

| Path | Content |
|---|---|
| `bootloader_app/main/bl_download.c/.h` | OD extension on 0x1F50:01: streaming write, image pipeline |
| `bootloader_app/main/bl_image.c/.h` | header check (magic, project name, chip), transform stage (empty), CRC-32 |
| `tools/update.py` | python-canopen: stop FW → wait for BL → download → check 0x1F57 → start → wait for FW |
| `tools/requirements.txt` | `canopen`, `python-can` |

## Steps

1. Before coding: compare the 0x1F57 coding and the 0x1F51 commands with
   CiA 302-3 and Zephyr's CANopenNode program-download module
   (`modules/canopennode` in the Zephyr tree) as a reference for hooking
   0x1F50. Correct object-dictionary.md if needed.
2. 0x1F50:01 write callback, called per SDO segment/block:
   - first data: header check; on failure abort the SDO (0x08000020) and set
     0x1F57 to "data format error";
   - `esp_ota_begin(ota_0, OTA_WITH_SEQUENTIAL_WRITES)`;
   - each chunk: transform → `esp_ota_write` → CRC update;
   - last chunk: `esp_ota_end`; store `fw_crc`, `fw_state`; update 0x1F56,
     0x1F57.
3. 0x1F57 bit 0 = 1 from the first chunk until the end. LED 10 Hz.
4. An SDO abort or timeout mid-transfer calls `esp_ota_abort`; `fw_state` =
   none. A new download can start without a reset.
5. Tune SDO block size and timeouts so that flash erase/write never stalls a
   block. Note the values and the measured transfer time in architecture.md §6.
6. `update.py --node 0x10 --bitrate 500 --interface <python-can args> <image.bin>`.

## Acceptance

- [ ] `update.py` updates a running FW to another version; 0x100A shows the
      new version; 0x1F56 equals the CRC-32 of the file.
- [ ] Transfer aborted in the middle (kill the script, or pull the bus) →
      after a power cycle the node is in the BL and a new update succeeds.
- [ ] Rejected with an SDO abort and a matching 0x1F57 value: image of
      another project, truncated image, image with one flipped bit, the BL
      image itself.
- [ ] Heartbeat stays regular during the download (no gap > 2 periods).

## Unverified → check here

- Block transfer survives the flash writes (ISR-safe reception, M1).
- `esp_ota_end` detects a flipped bit by the appended SHA-256.
