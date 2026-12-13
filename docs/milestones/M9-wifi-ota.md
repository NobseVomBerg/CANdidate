# M9 – Second FW slot, WiFi and OTA over WiFi

**Goal:** part 1 gives the FW a second app slot before the 1.0.0 tag, so
1.0.0 has its final flash layout. In part 2 the FW joins a WiFi network set
up through the OD and can be updated over WiFi, with signed images as a
build option. The CAN path (CiA 302-3 in the BL, `tools/update.py`, the
Bench) stays the reference.

**Needs:** part 1: M6; it comes before the acceptance run of M5. Part 2: M7.

## Decisions (owner, 2026-12-13)

- D1: two app slots, before 1.0.0 (part 1).
- D2: signed images, if they cause no trouble. They need no eFuse and come
  as a build option (see "Signed images").

## Part 1 – second FW slot

The FW cannot overwrite the slot it runs from, so OTA over WiFi needs a
second one:

```
# Name    Type  SubType  Offset    Size
nvs       data  nvs      0x9000    0x4000
otadata   data  ota      0xD000    0x2000
factory   app   factory  0x10000   0x80000    # BL app, unchanged
ota_0     app   ota_0    0x90000   0x180000   # FW, 1.5 MB
ota_1     app   ota_1    0x210000  0x180000   # FW, 1.5 MB
fctry     data  nvs      0x390000  0x6000     # factory data, moved
```

- The self-test copy of the FW image lives behind `fctry`: 0x3A0000, area
  0x60000 (the self-test FW image has 272848 bytes; that build has no
  modules).
- Every node needs one flash over USB with the new table. nvs, otadata,
  `factory` and `ota_0` keep their offsets, so node-ID, bitrate and saved
  parameters stay; the factory data is written again (`--fctry`).
- NVS namespace `upd` gets `fw_slot`, the slot of the FW the BL starts, and a
  CRC per slot (`fw_crc`, `fw_crc1`); `fw_state` stays one value, for the FW
  slot. The BL starts `fw_slot`, or the other slot if `fw_slot` holds no
  valid image.
- The BL downloads into the slot that is not `fw_slot`; the current FW stays
  untouched until the new image has passed `esp_ota_end`, then `fw_slot`
  moves to the new slot. At the start (0x1F51 = 1) the BL selects the other
  slot first, if it holds a valid image, and then `fw_slot`, so the IDF
  bootloader keeps the old FW to roll back to. Rollback (M6 block D) thus
  ends in the previous FW, in the BL only when there is none.
- A FW whose CANopen stack runs sets `fw_slot` to its own slot if it differs
  (after a rollback or a flash over USB). After a rollback it reports it once:
  EMCY 0x6200, error bit 0x41, info = the CRC of the rolled-back image, reset
  at once (unlike the BL's report of a rejected image, which stays active).
- 0x1F51, 0x1F56 and 0x1F57 keep their meaning for the FW in `fw_slot`; a
  running FW serves the CRC of its own slot in 0x1F56. After an aborted or
  refused download the old FW can be started again (0x1F51 = 1); with one
  slot the node stayed in the BL.
- `flash_all.py` writes the FW into `ota_0` and erases the first sector of
  `ota_1`.
- As built: `partitions.csv`, `flash_all.py`, `fwstate.c`, `persist.c`,
  `bl_control.c`, `bl_download.c`, the FW's `main.c` and `app_update.c`, the
  self test and `tests/fake_node.py`; BL 0.5.0, FW 0.6.0. Plugin 0.4.0 (Bench
  session): image limit 0x180000, the download sequence compares 0x1F56 of
  the started FW with the file, TC9104 starts the old FW, new TC9107.

Self test of part 1, in the order of the run:

| Step | Checks |
|---|---|
| 41, 42 | rollback without a previous FW: the other slot is empty, the BL runs and refuses the start; the image itself stays intact |
| 44 | download into the other slot while a FW exists; the old slot keeps its image and CRC |
| 45 | the new FW runs pending from `fw_slot`; the old slot is the rollback target |
| 46 | after its restart the previous FW runs, takes `fw_slot` back and sends EMCY 0x6200 (bit 0x41, info = CRC) and its reset; the new slot is "aborted" |
| 22, 24 | a rejected `ota_0` while `ota_1` holds a valid image; clear empties both slots and CRCs |
| 27, 29, 30, 43 | downloads go into the slot that is not the FW slot; an abort or a refused image leaves the FW slot |
| 47, 33 | a download aborted after 20 kB leaves the FW; 0x1F51 = 1 starts it from `fw_slot` |

Acceptance of part 1:

- [x] Update over CAN (`update.py`, Bench) from FW and from BL, twice in a
      row: the slot alternates, 0x1F56 shows the new CRC. `update.py` on a
      real bus (2026-12-13): from the FW into ota_1, then ota_0, from the BL
      into ota_1. Bench 1.0.206 with plugin 0.4.0 (2026-12-14): TC9101 to
      TC9107 pass in one report, about 46 s per download.
- [x] A new FW that does not confirm itself: the previous FW runs again,
      reports it and stays the FW the BL starts (self test steps 45, 46 and
      22, 2026-12-13).
- [x] A download stopped in the middle leaves the old FW; 0x1F51 = 1 starts
      it (self test step 47; TC9107 on a real bus, 2026-12-14).
- [x] Recovery pin → BL with the NVS kept; the BL starts the FW of `fw_slot`
      (2026-12-14: FW slot ota_1 kept, 0x1F57 = 0, 0x1F56 = its CRC; the start
      selected ota_0 as rollback target and ran the FW from ota_1).
- [x] The self test passes with the new offsets: all 47 steps (2026-12-13).

## Part 2 – WiFi module (`mod_wifi`, mask bit 3)

| Index | Content |
|---|---|
| 0x2500 | :01 SSID, :02 password (write only), :03 DHCP or static, :04 IP, :05 netmask, :06 gateway, :07 apply |
| 0x2501 | :01 state, :02 RSSI, :03 current IP, :04 MAC |
| 0x2502 | OTA: :01 URL, :02 start, :03 progress in %, :04 result |

- Station mode; reconnects with a growing pause. WiFi and lwIP on core 0.
- Password: a read is refused (SDO abort 0x06010001); it is in no log and no
  EDS default. At rest it is plain text in NVS: real encryption would need
  flash encryption, which burns eFuses and stays off. On CAN it travels as
  plain text anyway.
- The parameters are in `PERSIST_COMM`: 0x1010 saves, 0x1011 clears them.
  `CONFIG_ESP_WIFI_NVS_ENABLED` is off, so the WiFi driver keeps no second
  copy and NVS stays small.
- SNTP sets the clock once the node is online; the logger of M8 then writes
  date and time.

## OTA

- Write the URL, then start: the FW fetches the image (`esp_https_ota`, HTTP
  or HTTPS) into the other slot, checks project name and image, selects it
  and restarts. The new FW confirms itself or is rolled back.
- The OTA objects are CAN objects: a Bench case can start an OTA over SDO
  and watch the progress and the boot-up.

## Signed images (D2)

- Build option `-D CANDIDATE_SIGNING_KEY=<path>` (key file outside the repo;
  `flash_all.py --key <path>`): it turns on
  `CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT` with the check on update, and
  the build signs both apps. Without it every build stays as today, in CI
  and in a fresh clone too; CI builds once with a throwaway key.
- Scheme RSA-3072 (Secure Boot V2 format), which needs chip revision v3.0 or
  later; the board has v3.1 ([hardware.md](../hardware.md)), so a signed
  build sets `CONFIG_ESP32_REV_MIN_3`.
- A node with signed apps takes only images signed with the same key, over
  CAN (BL) and over WiFi (FW); the BL reports a refused image in 0x1F57.
  Flashing over USB stays open: closing it needs Secure Boot (eFuses).
- No eFuse is burned; the IDF bootloader checks nothing more at boot. A lost
  key costs one flash over USB with a new key.

## Acceptance of part 2

- [ ] The node joins the network set over SDO; 0x2501 shows IP and RSSI; the
      password cannot be read.
- [ ] OTA by URL: the new FW runs, the old one stays as a fallback; a FW that
      does not confirm itself returns to the old one.
- [ ] Heartbeat timing unchanged while an OTA transfer runs.
- [ ] Signed build: an unsigned image or one signed with another key is
      refused over CAN and over WiFi; a correctly signed one runs.
