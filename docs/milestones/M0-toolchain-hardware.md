# M0 – Toolchain and hardware

**Goal:** the board sends and receives raw CAN frames at 500 kbit/s, and the
facts the later milestones assume are measured.

**Needs:** board `d1mini32`, TJA1051T/3, CAN interface with CANopen Bench.

## Files

| Path | Content |
|---|---|
| `.gitignore` | `build/`, `sdkconfig`, `sdkconfig.old`, `managed_components/`, `dependencies.lock`, `__pycache__/` |
| `.gitmodules`, `components/CANopenNode` | submodule (see step 2) |
| `tools/twai_smoke/` | throw-away IDF app: sends one frame per second, echoes received frames with ID + 1 |

## Steps

1. Install ESP-IDF v6.1.1 (Windows: Espressif Installation Manager,
   `winget install Espressif.EIM-CLI`, then install v6.1.1 for the `esp32`
   target with `eim`). The version is fixed in
   [architecture.md](../architecture.md) §1 and `CLAUDE.md`.
2. `git submodule add -b fix-tx-overflow-latch https://github.com/NobseVomBerg/CANopenNode components/CANopenNode`
3. Read the chip: `esptool flash-id` and `esptool chip-id`. Write flash size
   and chip revision into [hardware.md](../hardware.md). If the flash is not
   4 MB, adapt the layout in architecture.md §3.
4. Wire the transceiver as in hardware.md. Check the LED polarity on GPIO2.
5. Build and flash `tools/twai_smoke` (pins from hardware.md; this app may use
   constants, it is deleted after M1).

## Without a transceiver

`SELF_TEST 1` in `twai_smoke.c` runs the controller in self-test and loopback
mode with RX taken from the TX pin. The node then receives its own frames and
the serial log shows one `rx 0x123` line per second. This proves toolchain,
driver calls and bit timing setup, not the bus.

## Acceptance

- [x] Self test: one `rx 0x123` per second in the serial log, counter rising.
- [x] Flash size, chip revision and IDF version are recorded. The LED polarity
      moved to M1 (first code that drives the LED).

Deferred until a transceiver is wired (run with `SELF_TEST 0`):

- [ ] The Bench trace shows the periodic frame without error frames.
- [ ] A frame sent from the Bench comes back with ID + 1.

## Checked here

- ESP-IDF v6.1.1 installs with EIM to `C:\esp\v6.1.1\esp-idf` (tools in
  `C:\Espressif\tools`); the `esp_twai` calls in architecture.md §5 exist.
- 4 MB flash, ESP32-D0WD-V3 revision v3.1.
- Self-test mode works with RX on the TX pin (`enable_self_test`,
  `enable_loopback`): the base for testing M1 without a bus.
