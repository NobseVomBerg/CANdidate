# Testing

## Levels

| Level | What | How | From |
|---|---|---|---|
| Build check | both apps compile for every board profile | `idf.py -D BOARD=<name> build` in `bootloader_app/` and `firmware/` | M1 |
| Host tests | the tools and facts that live in more than one file; no board, no bus | `python -m pytest tests`, also in CI | M6 |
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

## Host tests

`python -m pytest tests` with a plain Python (`pip install -r
tests/requirements.txt`); no ESP-IDF needed. CI: `.github/workflows/tests.yml`.

| File | Covers |
|---|---|
| `tests/test_update.py` | `tools/update.py` against a simulated node (`tests/fake_node.py`) on python-can's virtual bus: update from the FW and from the BL, `--no-start`, refused image, wrong CRC, missing boot-up |
| `tests/test_repo.py` | facts in more than one file: partition offsets, product codes, version format, `od_layout.h` and the EDS files against `OD.h` |
| `tests/test_od_export.py` | the layout number of `tools/od_export.py` |
| `tests/test_version.py` | `version_parse()`, compiled with the host C compiler (skipped where none is installed, as on the Windows development machine) |

- The simulated node is written for the test, because python-canopen's own
  SDO server refuses block downloads. It checks the update script, not the
  node.
- The image header check and the CRC of the BL depend on IDF structures; the
  self test covers them (steps 26, 29, 30).

## On-board self test

Until a transceiver is wired, and afterwards as a regression test without a
bus: the self-test build (`-D CANDIDATE_SELFTEST=1`) runs the controller in
loopback and plays the bus partner itself. Steps and commands are in the
milestone files; the log ends with `SELFTEST PASS` or `SELFTEST FAIL`.

```
python tools/flash_all.py --port <p> --selftest --erase
python tools/serial_log.py <p> 230
python tools/flash_all.py --port <p>      # afterwards: back to the normal builds
```

The run covers both apps and four image transfers (40 steps, about 3.5
minutes). `--selftest` also writes a copy of the FW image to 0x2A0000 as the
source of the download test. At the end the board runs the FW it downloaded
to itself.

## Bench details

Looked up in the Bench repository (`C:\Projects\CANopen-Bench` on the
development machine) in M2 by a scout; check a statement in the named file
before building on it.

- **Test format:** `docs/ablaeufe/testfall-format.md`. Bus steps include
  `nmt`, `sdo_read`, `sdo_write`, `wait`, `wait_for`, `expect_emcy`,
  `expect_no_emcy`, `can_send`, `lss_assign`, `lss_fastscan`, `scan`, `swdl`,
  `manual`; plugin steps are `<plugin>.<key>`. Small example:
  `examples/testcases/TC0003_nmt_transitions.yaml`.
- **Running tests:** no stand-alone CLI. The Bench must run and be connected;
  tests start through `POST /api/action` (`run_start` with test ids) or the
  MCP tool `tests_run`. HTML reports are written to `<workspace>\results\`.
- **EDS assignment:** `[DeviceInfo]` VendorNumber / ProductNumber of the EDS
  against 0x1018:01 / :02 of the node. Revision and serial do not count. EDS
  files live in `<workspace>\eds\`.
- **Plugins:** delivered as a wheel with the entry-point group
  `canopen_bench.plugins`. A vendor wheel bundles what belongs to the
  vendor's devices and is usually not public: EDS files, object panels,
  header files for name resolution, the download protocol. CANdidate is open
  source, so how its plugin is installed does not matter.
- **Object panels:** `*.panel.yaml`, format in `docs/panel-format.md`. They
  come from the plugin, not from the workspace.
- **Download protocol:** a `SwdlStrategy` returned by the plugin
  (`canopen_bench/plugin.py`, `docs/extending.md`). Firmware files are read
  from `<workspace>\firmware`.
- **LSS master:** switch state global, configure node-ID, store, fastscan
  (`canopen_bench/lss.py`). No bit-timing services.
- **Adapters:** IXXAT, PCAN, Vector, SocketCAN, demo mode.

A power cycle cannot be commanded over CAN. Tests that need one use the NMT
reset where that is equivalent and name the manual step where it is not.
