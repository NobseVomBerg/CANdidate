# M9 – WiFi and OTA over WiFi

**Goal:** the FW joins a WiFi network set up through the OD and can be
updated over WiFi. The CAN path (CiA 302-3 in the BL, `tools/update.py`, the
Bench) stays the reference.

**Needs:** M7. Decision D1 is due before the 1.0.0 tag (end of M5).

## Decision D1 (owner): two app slots

The FW cannot overwrite the slot it runs from, so OTA over WiFi needs a
second app slot:

```
# Name    Type  SubType  Offset    Size
nvs       data  nvs      0x9000    0x4000
otadata   data  ota      0xD000    0x2000
factory   app   factory  0x10000   0x80000    # BL app, unchanged
ota_0     app   ota_0    0x90000   0x180000   # FW, 1.5 MB
ota_1     app   ota_1    0x210000  0x180000   # FW, 1.5 MB
fctry     data  nvs      0x390000  0x6000     # factory data, moved
```

- A new layout is a major step ([versioning.md](../versioning.md)): every
  node needs one flash over USB, and its factory data must be written again
  (`flash_all.py --fctry`).
- **A (recommended if WiFi OTA is wanted):** change it before 1.0.0. The BL
  downloads into the slot that is not selected, so the current FW stays as a
  fallback; 0x1F51, 0x1F56 and 0x1F57 keep their meaning for the FW the BL
  would start. 1.0.0 then has the final layout.
- **B:** 1.0.0 with today's layout; WiFi OTA comes later as 2.0.0.
- With two slots, a FW that does not confirm itself falls back to the
  previous FW instead of the BL (rollback of M6 block D). The self-test copy
  of the FW image moves behind `fctry`; the self-test build has no modules.

## WiFi module (`mod_wifi`, mask bit 3)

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

## OTA

- Write the URL, then start: the FW fetches the image (`esp_https_ota`, HTTP
  or HTTPS) into the other slot, checks project name and image, selects it
  and restarts. The new FW confirms itself or is rolled back.
- Decision D2 (owner): signed images. ESP-IDF can check a signature on
  update without Secure Boot (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`), so
  no eFuse is burned. The private key stays out of git.
- The OTA objects are CAN objects: a Bench case can start an OTA over SDO
  and watch the progress and the boot-up.

## Acceptance

- [ ] The node joins the network set over SDO; 0x2501 shows IP and RSSI; the
      password cannot be read.
- [ ] OTA by URL: the new FW runs, the old one stays as a fallback; a FW that
      does not confirm itself returns to the old one.
- [ ] Update over CAN (`update.py`, Bench) works in the new layout, whichever
      slot runs.
- [ ] Heartbeat timing unchanged while an OTA transfer runs.
- [ ] The recovery pin still ends in the BL with the NVS kept.
