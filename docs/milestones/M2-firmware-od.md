# M2 – Firmware OD, LED, PDO, LSS, first system tests

**Goal:** the FW is a small CiA 401 node: LED by SDO and RPDO, addressable by
LSS, known to CANopen Bench by its EDS.

**Needs:** M1. Read [object-dictionary.md](../object-dictionary.md),
[architecture.md](../architecture.md) §4, §8 and [testing.md](../testing.md).

## Files

| Path | Content |
|---|---|
| `tools/od_export.py` | `python tools/od_export.py firmware`: runs the CANopenEditor CLI on `<app>/od/*.xdd` → `OD.c`, `OD.h`, `bench/eds/<name>.eds` |
| `firmware/od/candidate_fw.xdd`, `OD.c`, `OD.h` | FW OD (below) |
| `bench/eds/candidate_fw.eds` | generated |
| `firmware/main/app_led.c/.h` | 0x6200:01 ↔ LED, persistence of `led_state` |
| `firmware/main/app_info.c/.h` | fills 0x1009, 0x100A, 0x2000 at start |
| `components/co_port_esp32/co_lss.c` | LSS callbacks: bitrate check, activate, store |
| `components/co_port_esp32/co_selftest.c` | new self-test steps (below) |
| `bench/tests/01_basic.yaml`, `02_led.yaml`, `03_lss.yaml` | system tests (deferred, need a bus) |

## OD (edit `candidate_fw.xdd`, then `od_export.py`)

Start from the M1 file (CANopenNode DS301 profile). The `.xdd` must stay
loadable in the CANopenEditor GUI. EDS import loses CANopenNode's count
labels, so the `.xdd` is edited directly.

- Device identity: vendor name `CANdidate`, vendor number 0, product name
  `CANdidate FW`, product number 0x43440001 (the Bench assigns an EDS by
  `[DeviceInfo]` VendorNumber / ProductNumber against 0x1018:01 / :02).
- Kept: 0x1000 (= 0x00020191), 0x1001, 0x1003, 0x1008 (`CANdidate FW`), 0x1009
  and 0x100A (strings filled at start, room for 11 characters), 0x1014, 0x1015,
  0x1017 (= 1000), 0x1018 (:01 = 0, :02 = 0x43440001), 0x1200, RPDO1
  (0x1400, 0x1600 with one mapped object 0x62000108), TPDO1 (0x1800, 0x1A00,
  no mapping, for later modules).
- Disabled in the `.xdd` (CANopenEditor's disabled flag, not deleted): SYNC, TIME, heartbeat consumer, 0x1010 / 0x1011
  (return in M6), SDO client, RPDO2..n, TPDO2..n, everything else of the
  profile that the list above does not name. Switch the matching `CO_CONFIG_*`
  features off.
- New: 0x2000 and 0x6200 as in object-dictionary.md (RAM, 0x6200:01 RPDO
  mappable).

## Behaviour

- **LED:** OD extension on 0x6200 applies bit 0 to the LED on every write (SDO
  and RPDO). The value is persisted 2 s after the last change, from a
  low-priority context (never an NVS write in the 1 ms task), and restored at
  start. The M1 blink pattern is removed.
- **LSS:** pending node-ID and bitrate are static variables in `co_app`,
  loaded from persistence once at start (M1 passed pointers to locals to
  `CO_LSSinit`: fix). Store → `persist_set_node_id` / `_bitrate_kbit`.
  Activate bit timing → stop CAN, wait the switch delay, restart the node with
  the new bitrate (active until restart unless stored), wait the delay again.
  A new node-ID becomes active with NMT reset communication. The bitrate check
  accepts what `twai_new_node_onchip` accepts on this chip; record the list in
  architecture.md §8.
- **Version:** `firmware/version.txt` becomes 0.1.0.

## Self test (added steps, all through raw frames in loopback)

- Identity: 0x1000, 0x1018:02, 0x1008 (segmented SDO upload), 0x100A,
  0x2000:01 / :03 / :04 match their sources, 0x2000:05 the module mask (M7).
- LED: SDO write and RPDO1 change the LED state and read back; the state is in
  persistence after 2.5 s and restored after a restart.
- LSS: switch state global, inquire node-ID, configure node-ID 0x12 + store +
  reset communication → boot-up on 0x712; configure bit timing 250 kbit/s +
  activate → node runs at 250; node-ID 0xFF in NVS → no boot-up after
  restart, node answers LSS, fastscan finds it by its LSS address (fastscan
  addresses unconfigured nodes only) and it gets 0x10 again. Everything restored to 0x10 / 500 at the end.

## Acceptance

- [x] `od_export.py` regenerates `OD.c`, `OD.h` and the EDS without manual
      edits; the EDS carries VendorNumber 0 and ProductNumber 0x43440001.
- [x] Normal and self-test build pass without warnings from own code.
- [x] Self test: all M1 and M2 steps ok, `SELFTEST PASS`.

On a real bus:

- [x] EDS loaded in the Bench and assigned to the node.
- [x] TC9110 to TC9132 written and green in the Bench report (2026-12-10;
      TC9123, which needs an operator, in a run of its own).
- [x] LED polarity seen on the board (TC9123, 2026-12-10: active high).

## Known gap in the Bench

Its LSS master has switch global, configure node-ID, store and fastscan, but
no bit-timing services. Bitrate changes by LSS are covered by the self test
only until the Bench gets them.

## As built

- 15 self-test steps over four restart stages; a full run takes about 20 s.
- Measured LSS bit timing switch (switch delay 100 ms): about 400 ms to
  250 kbit/s, about 200 ms back to 500 kbit/s.
- `board_led_get()` and `co_port_active_bitrate_kbit()` exist for the self test.
- 0x2000:02 (BL version) reads 0 until M3 brings the BL image.
