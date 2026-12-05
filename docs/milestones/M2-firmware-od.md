# M2 – Firmware OD, LED, PDO, LSS, first system tests

**Goal:** the FW is a small CiA 401 node: LED by SDO and RPDO, addressable by
LSS, known to CANopen Bench by its EDS.

**Needs:** M1. Read [object-dictionary.md](../object-dictionary.md),
[architecture.md](../architecture.md) §8 and [testing.md](../testing.md).

## Files

| Path | Content |
|---|---|
| `firmware/od/candidate_fw.xdd`, `OD.c`, `OD.h` | full FW OD (column FW in object-dictionary.md, without 0x1F5x) |
| `firmware/main/app_led.c/.h` | 0x6200:01 ↔ LED, persistence of `led_state` |
| `firmware/main/app_info.c/.h` | fills 0x1018, 0x1009, 0x100A, 0x2000 at start |
| `components/co_port_esp32/co_lss.c` | LSS callbacks: store to persistence, bitrate switch |
| `bench/eds/candidate_fw.eds` | export from CANopenEditor |
| `bench/tests/01_basic.yaml`, `02_led.yaml`, `03_lss.yaml` | system tests |

## Steps

1. Look up in the Bench repository: YAML test format, how an EDS is assigned
   (which 0x1018 sub-indices), how object panels are defined, whether an LSS
   master exists. Write the result into testing.md ("Open: Bench details").
   If the Bench lacks something (e.g. LSS master), report it instead of
   working around it.
2. Extend the OD. Device type 0x00020191. RPDO1 maps 0x6200:01.
3. LED: OD extension on 0x6200 writes the pin; debounce and persist as in
   architecture.md §4; restore at start.
4. LSS: "store configuration" persists node-ID and bitrate; "activate bit
   timing" reconfigures the TWAI node after the switch delay. Supported
   bitrates: 1000, 800, 500, 250, 125, 50, 20, 10 kbit/s (drop those the ESP32
   revision cannot do; note it in architecture.md §8).
5. Export the EDS, load it into the Bench, write the three test files.

## Acceptance

- [ ] LED follows 0x6200:01 by SDO and by RPDO1; read-back matches.
- [ ] LED state survives a power cycle.
- [ ] LSS: switch state global, configure node-ID and bitrate, store, reset:
      the node comes up with the new values. Fastscan finds the node.
- [ ] An unconfigured node-ID (0xFF in NVS) leaves the node in LSS waiting
      state without boot-up message.
- [ ] `01_basic`, `02_led`, `03_lss` green in the Bench report.
