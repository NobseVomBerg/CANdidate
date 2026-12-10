# M1 – CANopenNode port, board profiles, persistence

**Goal:** a minimal FW app runs CANopenNode on `esp_twai`. Pins come from the
board profile, node-ID and bitrate from NVS. Without a transceiver the node
proves itself in an on-board self test.

**Needs:** M0. Read [architecture.md](../architecture.md) §4, §5, §8 and
[hardware.md](../hardware.md). Details of the port: [M1-port-design.md](M1-port-design.md).

## Files

| Path | Content |
|---|---|
| `cmake/candidate.cmake` | shared by both apps: `BOARD` (default `d1mini32`), `SDKCONFIG_DEFAULTS` = app defaults + `boards/<BOARD>.defaults` (+ `boards/selftest.defaults` with `-D CANDIDATE_SELFTEST=1`), `EXTRA_COMPONENT_DIRS`, `CANDIDATE_OD_DIR` = `<app>/od` |
| `boards/d1mini32.defaults` | pins and features from hardware.md, 4 MB flash |
| `boards/selftest.defaults` | `CONFIG_CANDIDATE_CAN_SELF_TEST=y` |
| `components/candidate_common/` | `Kconfig` (symbols from hardware.md + `CANDIDATE_CAN_SELF_TEST`), `board.h`, `persist.c/.h`, `version.c/.h` |
| `components/co_port_esp32/` | `CMakeLists.txt` (builds the CANopenNode sources and `${CANDIDATE_OD_DIR}/OD.c`), `CO_driver_target.h`, `CO_driver_esp32.c`, `co_app.c/.h`, `co_selftest.c` |
| `firmware/` | `CMakeLists.txt`, `sdkconfig.defaults`, `main/main.c`, `od/` |
| `firmware/od/` | copy of CANopenNode `example/OD.c`, `OD.h`, and `DS301_profile.xpd` as `candidate_fw.xdd` (replaced by the real OD in M2) |

## Steps

1. `cmake/candidate.cmake`, board files, `candidate_common` (API in the
   design file). Build an empty `firmware` app.
2. Driver and `co_app` as in the design file. Start from CANopenNode
   `example/CO_driver_blank.c`, `CO_driver_target.h` and `main_blank.c`.
3. `firmware/main/main.c`: `persist_init`, LED init, `co_app_start`. The LED
   flashes 100 ms on per second (shows the polarity; replaced in M2).
4. `co_selftest.c` and the self-test build.
5. Build both variants, flash the self-test build, read the log with
   `tools/serial_log.py`.
6. Delete `tools/twai_smoke` (the FW replaces it for the deferred bus test).

## Commands

Run in `firmware/` with the IDF environment active:

```
idf.py -D BOARD=d1mini32 build
idf.py -B build_selftest -D SDKCONFIG=build_selftest/sdkconfig -D CANDIDATE_SELFTEST=1 build
idf.py -B build_selftest -D SDKCONFIG=build_selftest/sdkconfig -p <port> flash
python ../tools/serial_log.py <port> 30
```

## Acceptance

Self test (no transceiver), each a line in the log, then `SELFTEST PASS`:

- [x] Boot-up message 0x700 + node-ID, heartbeat at the period of 0x1017.
- [x] SDO read 0x1000:00 and 0x1018:01..04; serial and revision match
      persistence and `version.txt`.
- [x] SDO write 0x1017 changes the heartbeat period; read of a missing object
      is aborted with 0x06020000.
- [x] NMT reset communication → new boot-up message.
- [x] 200 frames sent while NVS is written in a loop: all 200 received.
- [x] `node_id` 0x11 and `bitrate` 250 in NVS → after restart boot-up on
      0x711; values restored afterwards.

Build:

- [x] Normal and self-test build pass without warnings from own code.
- [x] No GPIO number outside `boards/`.

On a real bus (normal build):

- [x] Boot-up and heartbeat in the Bench trace, SDO read of 0x1018 from the
      Bench, no error frames (TC9110, TC9111, 2026-12-10).
- [ ] Short CANH–CANL briefly: the node recovers from bus-off by itself
      (the bus-off event goes through the RX queue; watch for a lost event).
- [x] LED polarity seen on the board (TC9123, 2026-12-10: active high).

## Decisions taken here

- Host tests start in M4 (image header check). Until then the on-board self
  test covers the hardware-free logic as well.
- The M1 OD is CANopenNode's example OD. Heartbeat time 0 in it is replaced
  by 1000 ms at start until the real OD exists.
