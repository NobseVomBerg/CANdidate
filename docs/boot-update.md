# Boot chain, update and rollback

The details behind sections 2, 6 and 7 of [architecture.md](architecture.md).
Unverified statements name the milestone that tests them.

## Boot chain and image check

Requirement: the FW starts only if its checksum is correct; otherwise the node
stays in the BL.

- Every ESP-IDF app image ends with a SHA-256 hash, appended by the build.
- The IDF bootloader verifies the selected image on every start and falls back
  to `factory` if the check fails (verified in M3, see below).
  `CONFIG_BOOTLOADER_SKIP_VALIDATE_*` options stay off.
- `otadata` selects the app: erased → `factory` (BL), valid entry → `ota_0`
  or `ota_1`. NVS `fw_slot` names the FW slot, the slot of the FW the BL
  starts.
- If the BL runs although `otadata` selects the FW slot, the IDF bootloader
  has rejected the FW: the BL reports it (emergency 0x6200, 0x1F57 = 0x02) and
  refuses to start the FW until a new image is loaded or the FW is cleared.
  Only a broken `ota_0` ends there: a broken `ota_1` falls back to a valid
  `ota_0`, because the IDF bootloader tries the slots below the selected one
  first.
- The BL app additionally verifies the image after a download and before it
  selects the slot, and reports the result in 0x1F57.
- Rejected alternative: BL app runs on every start and chain-loads the FW. It
  needs custom code in the IDF bootloader and a second reset.

Measured (M3, d1mini32, normal builds): `co_app: running` after 410 ms in the
BL and 312 ms in the FW (device log time, plus about 60 ms ROM time).
Fallback verified on the board: a corrupted, selected ota_0 is refused by the
IDF bootloader (`OTA app partition slot 0 is not bootable`) and `factory`
starts.

## App rollback

`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`: a FW that the BL started is "pending"
until it confirms itself, which it does when its CANopen stack runs.

- A pending FW that resets, or is still unconfirmed 10 s after its start and
  therefore restarts, is marked "aborted".
- If the other slot holds a valid image, the BL selected it as rollback target
  and the IDF bootloader starts that previous FW. It takes the FW slot back
  and reports the rollback once: emergency 0x6200, error bit 0x41, info = the
  CRC of the rolled-back image, reset at once, so the error register stays 0
  (self test steps 44 to 46, M9). It reports the same when the IDF bootloader
  could not load the new FW and started it instead; the new slot is then
  still "pending" (verify in M9).
- Without a valid previous FW the IDF bootloader starts the BL, which treats
  the FW like a rejected image (steps 41 and 42).
- A power cycle before the confirmation of a first start also rolls back. An
  image selected by `flash_all.py` has no state and is never rolled back.
- A FW older than 0.5.0 never confirms itself: started by BL 0.4.0 or later,
  it is rolled back at its next reset (from the IDF code; verify in M5).
- Confirming pulls in the image check of IDF: the FW image grew by 30 kB.

## Update flow (CiA 302-3)

1. FW gets 0x1F51:01 = 0 (stop): erases `otadata`, restarts → BL runs.
2. BL receives the unchanged IDF app image by SDO block transfer on 0x1F50:01.
   It checks image magic and project name in the first block, then writes with
   `esp_ota_write` into the slot that is not the FW slot.
3. After the last segment `esp_ota_end` verifies the image. The BL stores the
   CRC-32 of the image for that slot, makes it the FW slot, sets `fw_state`
   and updates 0x1F56 and 0x1F57.
4. 0x1F51:01 = 1 (start): the BL verifies the FW slot, selects the other slot
   first if it holds a valid image (the rollback target), then the FW slot,
   and restarts. The FW serves the CRC of its own slot in 0x1F56; the download
   sequence compares it with the file, so a rollback shows as a failed update.

- `esp_ota_begin` runs with `OTA_WITH_SEQUENTIAL_WRITES`: erasing the whole
  partition at once could exceed the SDO timeout.
- An aborted or refused transfer leaves the FW slot as it was: the node stays
  in the BL, 0x1F57 tells why (0x02 aborted, 0x06 image refused, 0x0A write
  error), and 0x1F51 = 1 starts the old FW (self test step 47, TC9107).
- Measured in the loopback self test (500 kbit/s, 258528-byte image, block
  transfer): 12.0 s, 21 kB/s; the heartbeat stays regular (largest gap
  1007 ms at a 1000 ms period). Segmented, as CANopen Bench sends it: 270224
  bytes in 41.1 s, 6.6 kB/s. The BL answers the last request after the image
  check, 112 ms for that image.
- Measured on a real bus (IXXAT USB-to-CAN V2, 500 kbit/s, 256624-byte
  image): a whole run of `tools/update.py` takes about 16 s, the switch to the
  BL, the block transfer, the image check and the start included. With two
  slots (2026-12-13, 257424 bytes) the BL logged 10.3 to 11.5 s from the start
  of the download to the stored image.
- A download starts with or without a preceding clear (0x1F51 = 3); the clear
  empties both slots.
- Image pipeline in the BL: header check → transform → flash write. The
  transform stage is empty. It is the place for decryption in proprietary
  devices; the protocol does not change.
- Flash Encryption and Secure Boot stay disabled (they burn eFuses for good).
  Signed images without Secure Boot are planned as a build option
  ([M9](milestones/M9-wifi-ota.md)).
- CiA 710 (generic bootloader) was not available when this was written.

## Recovery

`CONFIG_BOOTLOADER_FACTORY_RESET` with `OTA_DATA_ERASE`: holding the recovery
pin for 5 s after reset erases `otadata` → BL. No data partition is erased
(`CONFIG_BOOTLOADER_DATA_FACTORY_RESET` is empty), so `nvs` keeps node-ID,
bitrate, saved parameters, the FW slot and the FW CRCs (checked on a real bus
in M3; the FW slot in M9: the BL then starts the FW of `fw_slot`). While the
pin stays on GND, every reset ends in the BL again (the FW start of the BL
included) and comes 5 s later. The pin is part of the board profile; a board
without it disables the option. It is meant for a node without USB access:
over USB, `flash_all.py --boot bl` erases `otadata` the same way.
