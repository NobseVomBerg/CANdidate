# Testing

## Levels

| Level | What | How | From |
|---|---|---|---|
| Build check | both apps compile for every board profile | `idf.py -D BOARD=<name> build` in `bootloader_app/` and `firmware/` | M1 |
| Host tests | hardware-free logic in `candidate_common` (persistence schema, version coding, image header check) | IDF host target (`linux`) or Unity; decide in M1 | M1 |
| System tests | behaviour of the real node on the bus | CANopen Bench, YAML test cases, trace + HTML report | M2 |

## System tests with CANopen Bench

- The node is tested as a black box through a locally running CANopen Bench
  and a CAN interface. The Bench delivers a bus trace and, for test runs, an
  HTML report.
- Test cases live in `bench/tests/`, EDS files in `bench/eds/`, the SWDL
  plugin in `bench/plugin/`.
- Every function gets system tests, not only the update. A milestone is done
  when its tests are in `bench/tests/` and the report is green.
- Negative tests belong to each function (wrong image, aborted transfer,
  invalid node-ID, write to a read-only object).

| Function | Test file (planned) | Milestone |
|---|---|---|
| Boot-up, heartbeat, identity | `01_basic.yaml` | M2 |
| LED by SDO and RPDO, persistence over power cycle | `02_led.yaml` | M2 |
| LSS: node-ID and bitrate, store, fastscan | `03_lss.yaml` | M2 |
| FW ↔ BL switch, recovery | `04_bootloader.yaml` | M3 |
| Program download, good and bad images, abort | `05_swdl.yaml` | M5 |
| Store / restore, fault injection | `06_template.yaml` | M6 |

## Open: Bench details

The YAML format, the plugin interface, EDS assignment and LSS-master support
of CANopen Bench are **not described here yet**. Look them up in the Bench
repository (`C:\Projects\CANopen-Bench` on the development machine) when M2
starts, and add a short section here with the test format and the commands to
run a test file and to find its report.

A power cycle cannot be commanded over CAN. Tests that need one use the NMT
reset where that is equivalent and name the manual step where it is not.
