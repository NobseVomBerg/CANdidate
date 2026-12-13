# M4 – Program download in the bootloader

**Goal:** the BL receives a FW image by SDO (block or segmented transfer),
writes it to `ota_0`, checks it and starts it. A reference script does the
whole update over a real bus.

**Needs:** M3. Read [architecture.md](../architecture.md) §6 and the
0x1F5x tables in [object-dictionary.md](../object-dictionary.md).

## Files

| Path | Content |
|---|---|
| `bootloader_app/main/bl_download.c/.h` | OD extension on 0x1F50:01: streaming write, image pipeline |
| `bootloader_app/main/bl_image.c/.h` | header check, transform stage (empty), CRC-32 |
| `bootloader_app/main/bl_control.c` | flash status and FW state follow the download; 0x1F51 = 2 |
| `bootloader_app/version.txt` | 0.2.0 |
| `tools/update.py`, `tools/requirements.txt` | reference update with python-canopen (written here, run when a bus exists) |
| `tools/flash_all.py` | `--selftest` also writes a copy of the FW image to 0x3A0000 as the source for the download test |
| `bootloader_app/main/selftest_steps.c`, `firmware/main/selftest_steps.c` | download stages |

## Design

- **Stream:** the 0x1F50:01 write callback gets the data in chunks from the SDO
  server (block and segmented transfer use the same callback).
  1. The first 288 bytes are collected before anything is written: image magic
     0xE9, chip ESP32, app descriptor magic, project name `candidate_fw`.
     Mismatch → SDO abort 0x08000020, 0x1F57 = 0x06 (data format error).
  2. `esp_ota_begin(ota_0, OTA_WITH_SEQUENTIAL_WRITES)`, `otadata` erased,
     `fw_state` = none, 0x1F57 = 0x01 (busy).
  3. Each chunk: transform (identity; the place for decryption) →
     `esp_ota_write` → CRC-32 update. Write error → abort 0x06060000,
     0x1F57 = 0x0A (flash write error).
  4. Last chunk: `esp_ota_end`. Failure → abort 0x08000020, 0x1F57 = 0x06.
     Success → `fw_crc` and `fw_state` = valid stored, 0x1F56 = CRC-32 (IEEE,
     over the transferred bytes), 0x1F57 = 0, 0x2000:03 = new FW version.
- **Abort:** an SDO abort from the client or an SDO timeout ends the stream:
  `esp_ota_abort`, 0x1F57 = 0x02 (no valid program). A new download can start
  at once, without reset or clear. A reset in the middle leaves the node in
  the BL without a FW.
- **Clear is optional:** a download starts with or without a preceding
  0x1F51 = 3. 0x1F51 always reads 0 in the BL.
- **0x1F51 = 2 (reset):** restarts the node without changing the selection.
- **0x1F51 = 1** after a good download works as in M3 (full image check, then
  restart).
- **LED:** 10 Hz while a download is in progress.
- **Timeouts:** SDO server timeout stays 1000 ms. `esp_ota_end` checks the
  whole image before the last answer; `update.py` waits 10 s for it.

## `tools/update.py`

`python tools/update.py --interface ixxat --channel 0 --bitrate 500 --node 0x10 <image.bin>`

1. Read 0x1018:02. If it is the FW: write 0x1F51 = 0, wait for the boot-up of
   the BL.
2. Check 0x1018:02 = BL. Block download of the file to 0x1F50:01.
3. Read 0x1F57 (must be 0) and 0x1F56 (must equal the CRC-32 of the file).
4. Write 0x1F51 = 1, wait for the boot-up, check 0x1018:02 = FW and 0x1F56 = the
   CRC-32 of the file (another CRC: the new FW was rolled back and the previous
   one runs), print 0x100A.

Exit code 0 only if every step succeeded. `--no-start` stops after step 3.

## Self test (loopback; the test plays the SDO client)

After the M3 stages the BL has no FW. Sources: the FW copy at 0x3A0000 and the
BL's own image in `factory`.

1. Segmented download of the BL image → refused at the header check, 0x1F57 =
   0x06.
2. Segmented download of the FW copy, aborted by the client after 20 kB →
   0x1F57 = 0x02; a restart in this state comes back as BL without FW.
3. Block download of the FW copy with one flipped bit at 50 % → refused at the
   end, 0x1F57 = 0x06, `fw_state` none, 0x1F51 = 1 refused.
4. Block download of the FW copy → 0x1F57 = 0, 0x1F56 = CRC-32 computed by the
   test, `fw_state` valid, 0x2000:03 = FW version. Largest heartbeat gap and
   transfer time are logged.
   Step 43 repeats it with a segmented transfer, the way CANopen Bench sends a
   download; for both the time to the answer of the last request is logged.
   With two FW slots ([M9](M9-wifi-ota.md)) step 30 writes `ota_1` and step 43
   `ota_0`: each goes into the slot that is not the FW slot.
5. 0x1F51 = 2 → BL again, FW still valid. A segmented download aborted after
   20 kB leaves it (step 47, M9): 0x1F57 = 0x02, 0x1F51 = 1 → FW runs from the
   FW slot, its 0x1F56 equals the CRC. `SELFTEST PASS` in the FW; the board
   keeps a working FW.

## Acceptance

- [x] All builds pass without warnings from own code.
- [x] Self test: all stages ok, `SELFTEST PASS`.
- [x] Heartbeat gap during the download ≤ 2 periods; transfer time and rate are
      noted in architecture.md §6.

On a real bus:

- [x] `update.py` updates a running FW to another version over the bus
      (2026-12-10: 0.5.0 to a test build 0.5.100 and back; the FW stays after
      a reset).
- [x] Bus pulled in the middle of a transfer → after a power cycle the node is
      in the BL and a new update succeeds (2026-12-10: the Bench's download cut
      at 20 % by pulling the CAN plug; after the power cycle 0x1F57 = 0x02,
      then `update.py` from the BL).

## Checked before coding

The 0x1F51 commands and the 0x1F57 coding match Zephyr's CANopen program
download module (`modules/canopennode/canopen_program.c`, Zephyr v3.7): 0 stop,
1 start, 2 reset, 3 clear; status = error code << 1 | in-progress bit. Zephyr
demands a clear before the download; this BL accepts both.

## As built

- Self-test steps 26 to 33 and 43 pass. Block download of the 258528-byte FW image in
  loopback at 500 kbit/s: 12.0 s, 21 kB/s, largest heartbeat gap 1007 ms at a
  1000 ms period.
- Abort detection: the SDO server gives no notification. `bl_download_poll`
  (from `on_1ms`) ends the open stream when the SDO server is idle again
  (client abort or the 1 s timeout): 0x1F57 = 0x02, `otadata` stays erased. A
  new first chunk at offset 0 also drops an open stream. Stream and poll
  share a mutex; the poll only tries the lock and never waits for a flash
  write.
- The SDO server hands the transfer size to the BL with the last chunk, for
  block and segmented transfer, so the BL needs no announced size (a download
  without one was not tested).
- Segmented download of the 270224-byte self-test image (step 43): 41.1 s,
  6.6 kB/s in loopback. The answer to the last segment, like the answer to
  the end of a block transfer, comes after the image check: 112 ms here.
- The header is judged when the first chunk (up to 900 bytes, the SDO buffer)
  is complete. A refused header leaves an installed FW untouched and startable;
  0x1F57 then shows the format error until the next restart.
- The CRC-32 is computed over the transferred bytes, before the transform
  stage.
- 0x1F51 = 2 is also new in the FW, so the FW version is 0.3.0.
- `flash_all.py --selftest` also writes the FW image to 0x3A0000 as the
  download source.
- `tools/update.py` passes the host tests against a simulated node
  (`tests/test_update.py`); they found that a missing boot-up ended in a
  traceback instead of exit code 1. On a real bus it runs as well; the timing
  is in architecture.md §6.
