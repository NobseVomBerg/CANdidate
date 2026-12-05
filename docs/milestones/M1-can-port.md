# M1 – CANopenNode port, board profiles, persistence

**Goal:** a minimal FW app runs CANopenNode on `esp_twai`. Pins come from the
board profile, node-ID and bitrate from NVS.

**Needs:** M0. Read [architecture.md](../architecture.md) §4, §5, §8 and
[hardware.md](../hardware.md).

## Files

| Path | Content |
|---|---|
| `components/candidate_common/Kconfig` | board symbols from hardware.md |
| `components/candidate_common/board.h` | accessors for pins and features |
| `components/candidate_common/persist.c/.h` | NVS access, keys and defaults from architecture.md §4, schema check |
| `components/candidate_common/version.c/.h` | revision coding, versions from `esp_app_desc_t` of both partitions |
| `components/co_port_esp32/CO_driver_target.h` | CANopenNode target types, locks, `CO_CONFIG_*` (SDO block, LSS slave) |
| `components/co_port_esp32/CO_driver_esp32.c` | `CO_CANmodule_init`, `CO_CANsend`, RX queue, bus-off recovery, `CO_CANmodule_process` |
| `components/co_port_esp32/co_app.c/.h` | start-up sequence and tasks shared by BL and FW (mainline, 1 ms, RX dispatch) |
| `boards/d1mini32.defaults` | first board profile |
| `firmware/` | IDF project: `CMakeLists.txt` (BOARD handling), `sdkconfig.defaults`, `main/main.c`, `od/` with a minimal OD |

## Steps

1. `candidate_common`: Kconfig, `board.h`, `persist`, `version`. No CAN yet.
2. Driver: start from CANopenNode `example/CO_driver_blank.c`; the
   `espressif/canopennode` component is a reference for the TWAI calls only.
   Implement the TX-overflow handling as in the fork's fix.
3. `co_app`: `CO_new` → `CO_CANinit` → `CO_LSSinit` → `CO_CANopenInit` →
   `CO_CANopenInitPDO` → tasks. NMT reset communication re-runs the sequence,
   reset node restarts the chip.
4. Minimal OD in CANopenEditor: 0x1000, 0x1001, 0x1017, 0x1018, 0x1200.
5. `firmware/` uses the default single-app partition table until M3.
6. Decide the host-test setup (see [testing.md](../testing.md)) and add tests
   for `persist` defaults and the revision coding.
7. Delete `tools/twai_smoke`.

## Acceptance

- [ ] Boot-up message 0x710 and heartbeat every 1000 ms in the Bench trace.
- [ ] SDO read of 0x1018:01..04 returns the values from
      [object-dictionary.md](../object-dictionary.md).
- [ ] Changing `node_id` / `bitrate` in NVS takes effect after a reset.
- [ ] Short CANH–CANL briefly: the node recovers from bus-off by itself.
- [ ] `idf.py -D BOARD=d1mini32 build` passes without warnings from own code.
- [ ] No GPIO number outside `boards/`.

## Unverified → check here

- Reception stays alive during a flash write with
  `CONFIG_TWAI_ISR_CACHE_SAFE` (write NVS in a loop while the Bench sends).
