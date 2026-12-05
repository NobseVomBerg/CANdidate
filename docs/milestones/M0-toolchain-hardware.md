# M0 – Toolchain and hardware

**Goal:** the board sends and receives raw CAN frames at 500 kbit/s, and the
facts the later milestones assume are measured.

**Needs:** board `d1mini32`, TJA1051T/3, CAN interface with CANopen Bench.

## Files

| Path | Content |
|---|---|
| `.gitignore` | add to the existing file: `build/`, `sdkconfig`, `sdkconfig.old`, `managed_components/`, `dependencies.lock`, `__pycache__/` |
| `.gitmodules`, `components/CANopenNode` | submodule (see step 2) |
| `tools/twai_smoke/` | throw-away IDF app: sends one frame per second, echoes received frames with ID + 1 |

## Steps

1. Install ESP-IDF v6.1.x (Windows: Espressif Installation Manager). Write the
   exact version into [architecture.md](../architecture.md) §1 and into
   `CLAUDE.md` (commands).
2. `git submodule add -b fix-tx-overflow-latch https://github.com/NobseVomBerg/CANopenNode components/CANopenNode`
3. Read the chip: `esptool flash-id` and `esptool chip-id`. Write flash size
   and chip revision into [hardware.md](../hardware.md). If the flash is not
   4 MB, adapt the layout in architecture.md §3.
4. Wire the transceiver as in hardware.md. Check the LED polarity on GPIO2.
5. Build and flash `tools/twai_smoke` (pins from hardware.md; this app may use
   constants, it is deleted after M1).

## Acceptance

- [ ] The Bench trace shows the periodic frame without error frames.
- [ ] A frame sent from the Bench comes back with ID + 1.
- [ ] Flash size, chip revision, LED polarity and IDF version are recorded.

## Unverified → check here

- ESP-IDF version and the `esp_twai` API names used in architecture.md §5.
- 4 MB flash.
