# Testing

## Levels

| Level | What | How | From |
|---|---|---|---|
| Build check | both apps compile for every board profile, the FW also for every setup | `idf.py -D BOARD=<name> build` in `bootloader_app/` and `firmware/`; setups as in [modules/README.md](modules/README.md) | M1, setups M7 |
| Host tests | the tools, the plugin and the facts that live in more than one file; no board, no bus | `python -m pytest tests bench/plugin/tests`, also in CI | M6 |
| System tests | behaviour of the real node on the bus | CANopen Bench, YAML test cases, trace + HTML report | M2 |

## System tests with CANopen Bench

- The node is tested as a black box through a locally running CANopen Bench
  and a CAN interface. The Bench delivers a bus trace and, for test runs, an
  HTML report.
- The plugin package under `bench/plugin/` (M5) holds the test cases, the EDS
  files and the panels; `bench/README.md` says how to set up a Bench.
- Every function gets system tests, not only the update. A milestone is done
  when its tests are in `bench/tests/` and the report is green.
- Negative tests belong to each function (wrong image, aborted transfer,
  invalid node-ID, write to a read-only object).

| Function | Cases | Milestone | Where they run |
|---|---|---|---|
| Boot-up, heartbeat, identity, SDO aborts, NMT states | TC9110–9114 | M2 | 9111 and 9112 (in part) also in demo mode |
| LED by SDO and RPDO, across a restart, by eye | TC9120–9123 | M2 | 9120 also in demo mode; 9123 needs an operator |
| LSS: node-ID with store, unconfigured node and fastscan, bit timing | TC9130–9132 | M2 | bus, CANdidate alone on it |
| FW ↔ BL, program control, clear, recovery pin, BL LED | TC9140–9146 | M3 | 9140, 9142–9144 also in demo mode; 9145, 9146 need an operator |
| Program download: good and bad images, stop | TC9101–9107 | M4, M5, M9 | demo mode except 9105 and 9107 |
| Store / restore | TC9150–9152 | M6 | bus, only at node-ID 0x10 and 500 kbit/s |
| Fault injection | TC9160–9164 | M6 | bus |
| Display module: objects, page, lines as text, brightness, store / restore, by eye | TC9401–9407 | M8 | a build with the module (skipped elsewhere); 9401–9404 also in the plugin's tests on the demo bus; 9405 bus, only at node-ID 0x10 and 500 kbit/s; 9406, 9407 need an operator |

The cases are files in `bench/plugin/cob_candidate/testcases/`. Each starts
and ends with the FW running at node-ID 0x10, LED off, heartbeat 1000 ms,
nothing stored. On a real bus (the tested setup in
[hardware.md](hardware.md), IXXAT USB-to-CAN V2, 500 kbit/s) all 31 cases
without an operator passed in one report on 2026-12-14 (Bench 1.0.206,
plugin 0.4.0, BL 0.5.0, FW 0.6.0).

The three cases that need an operator are not part of a regular run (owner,
2026-12-14). Run them when a change touches what they check: TC9123 the LED,
its pin or its polarity; TC9145 the recovery pin or the options of the IDF
bootloader; TC9146 the LED of the BL. They last passed on 2026-12-10; the
recovery pin was checked again by hand with two FW slots on 2026-12-14
([M9](milestones/M9-wifi-ota.md)).

A Bench test case cannot check: the data length of a frame (a boot-up has
exactly one byte), times below about 1 s (heartbeat periods are tested at
2000 ms), how long an SDO answer takes, the text of 0x100A against the code
in 0x1018:03, and the bitrate as a precondition. The demo bus does not
simulate heartbeat times, a stopped node, RPDO, LSS, store / restore, fault
injection or the boot-up after an NMT reset.

## Host tests

`python -m pytest tests bench/plugin/tests` with a plain Python (`pip install
-r tests/requirements.txt`, and `pip install -e bench/plugin` for the plugin's
Bench tests: it brings `canopen-bench` from PyPI); no ESP-IDF needed. CI:
`.github/workflows/tests.yml` installs both and also builds the plugin wheel
(artifact `cob-candidate-wheel`).

| File | Covers |
|---|---|
| `tests/test_update.py` | `tools/update.py` against a simulated node (`tests/fake_node.py`) on python-can's virtual bus: update from the FW and from the BL, `--no-start`, refused image, wrong CRC, rollback, the file check before the bus is touched |
| `tests/test_fake_node_segmented.py` | the simulated node itself: block and segmented download, header check, flash status, identity objects, rollback |
| `tests/test_repo.py` | facts in more than one file: partition offsets, product codes, version format, image limits and demo versions of the plugin; for every OD (both apps, every setup) `od_layout.h` and the EDS against `OD.h` and the XDD it was made from, OD entries in index order; setup files and their generated files, the build folders of `flash_all.py`, the module mask bits against the module table, the setup masks of the plugin |
| `bench/plugin/tests/` | the plugin (written by the Bench session): image reading, download sequence; with an installed Bench also the demo bus and the virtual bus against the simulated node |
| `tests/test_od_export.py` | `tools/od_export.py`: the layout number, the merge of module fragments (objects added, a disabled base object replaced, conflicts refused), the modules of a setup file |
| `tests/test_version.py` | `version_parse()`, compiled with the host C compiler (skipped where none is installed, as on the Windows development machine) |

- The simulated node is written for the tests, because python-canopen's own
  SDO server refuses block downloads. It follows the BL's rules for flash
  status and header check; it checks the update sequence, not the node.
- The image header check and the CRC of the BL depend on IDF structures; the
  self test covers them (steps 26, 29, 30).

## On-board self test

Until a transceiver is wired, and afterwards as a regression test without a
bus: the self-test build (`-D CANDIDATE_SELFTEST=1`) runs the controller in
loopback and plays the bus partner itself. Steps and commands are in the
milestone files; the log ends with `SELFTEST PASS` or `SELFTEST FAIL`.

```
python tools/flash_all.py --port <p> --selftest --erase
python tools/serial_log.py <p> 400
python tools/flash_all.py --port <p>      # afterwards: back to the normal builds
```

The run covers both apps, both FW slots and six image transfers (47 steps,
under 400 s). `--selftest` also writes a copy of the FW image to 0x3A0000 as
the source of the download test; `flash_all.py` leaves `ota_1` without a
valid image, which steps 41 and 42 need. A run that ended with `SELFTEST
PASS` leaves it so too; after an interrupted run, flash again. At the end the
board runs the FW it downloaded to itself, from `ota_0`.

## Bench details

Looked up in the Bench repository (`C:\Projects\CANopen-Bench` on the
development machine) in M2 by a scout; check a statement in the named file
before building on it.

- **Test format:** `docs/ablaeufe/testfall-format.md`. Bus steps include
  `nmt`, `sdo_read`, `sdo_write`, `wait`, `wait_for`, `expect_emcy`,
  `expect_no_emcy`, `can_send`, `lss_assign`, `lss_fastscan`, `scan`, `swdl`,
  `manual`; plugin steps are `<plugin>.<key>`. Small example:
  `examples/testcases/TC0003_nmt_transitions.yaml`. One case per file
  `TC<id>_<name>.yaml`; a plugin ships its cases through `testcase_dirs()`.
- **Running tests:** no stand-alone CLI. The Bench must run and be connected;
  tests start through `POST /api/action` (`run_start` with test ids) or the
  MCP tool `tests_run`. HTML reports are written to `<workspace>\results\`.
- **EDS assignment:** `[DeviceInfo]` VendorNumber / ProductNumber of the EDS
  against 0x1018:01 / :02 of the node. Revision and serial do not count. EDS
  files live in `<workspace>\eds\`. After a boot-up the Bench reads the
  identity again and reassigns the EDS (Bench change of 2026-12-06).
- **Plugins:** delivered as a wheel with the entry-point group
  `canopen_bench.plugins`. A vendor wheel bundles what belongs to the
  vendor's devices and is usually not public: EDS files, object panels,
  header files for name resolution, the download protocol. CANdidate is open
  source, so how its plugin is installed does not matter.
- **Object panels:** `*.panel.yaml`, format in `docs/panel-format.md`. They
  come from the plugin, not from the workspace.
- **Download protocol:** a `SwdlStrategy` returned by the plugin
  (`canopen_bench/plugin.py`, `docs/extending.md`). Firmware files are read
  from `<workspace>\firmware`. The Bench downloads segmented with announced
  size, never by block transfer (`bench.bus.sdo_download`).
- **Known Bench issue (2026-12-06):** after an abort, python-canopen's
  `close()` sends more frames. The reported abort code can be the wrong one,
  and a download the Bench cancels reaches the node as a short transfer
  (CANdidate: abort 0x06070013, then 0x1F57 = 0x02). The Bench session
  proposes a fix.
- **LSS master:** switch state global, configure node-ID, store, fastscan
  (`canopen_bench/lss.py`). No bit-timing services.
- **Adapters:** IXXAT, PCAN, Vector, SocketCAN, demo mode.

A power cycle cannot be commanded over CAN. Tests that need one use the NMT
reset where that is equivalent and name the manual step where it is not.
