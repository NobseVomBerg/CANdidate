# M5 – CANopen Bench integration

**Goal:** CANopen Bench updates the node with its own download function
(SWDL), shows object panels for BL and FW, and runs the system tests of
CANdidate.

**Needs:** M4, and a transceiver for every bus test. Bench facts are in
[testing.md](../testing.md).

## Decisions (owner, 2026-12-06)

- The plugin lives in this repo under `bench/plugin/`: package
  `cob-candidate`, module `cob_candidate`, entry point `candidate` in the group
  `canopen_bench.plugins`. EDS, image format and download sequence change with
  the firmware; the Bench stays vendor-neutral.
- The Bench session "Vendor-Plugin lokal" writes the plugin. It writes only
  below `bench/` (not in the package's `eds/`) and commits nothing. This session
  supplies the CANdidate side and reviews.
- The Bench reads the identity again after a boot-up and reassigns the EDS
  (Bench change). So `seed_eds` has two rows without `when`: 0x0·0x43440001
  (FW) and 0x0·0x43440002 (BL).
- The Bench downloads segmented with announced size. Block transfer for
  download strategies comes later, if the measurement on the bus asks for it.

## Plugin (written by the Bench session)

| Part | Content |
|---|---|
| Download strategy | the sequence of `tools/update.py` through `bench.bus` (`sdo_read`, `sdo_write`, `sdo_download`); a boot-up is awaited by polling 0x1018:02 |
| `describe_firmware` | magic 0xE9 and app descriptor; `None` for an image that is not `candidate_fw` or is larger than 0x180000 (one FW slot) |
| EDS | both files in the package |
| Panels | FW: LED, device info, program control, store / restore, fault injection. BL: program control, flash status, store / restore, device info |
| Commands | program control, store and restore as named values in the panels (`symbols/candidate.h`); no flow buttons, they would land in the Bench's addressing box |
| System tests | one case per file `TC<id>_<name>.yaml` in the package (`testcase_dirs()`); negative cases with plugin steps `candidate.<key>` |
| Demo mode | `DemoHook` for 0x1018, 0x1008, 0x100A and 0x1F50/51/56/57 per state; boot-up by `bus.queue_raw` |

The download sequence is one module in the package, written against a small
interface (read, write, download, wait). Two adapters: `bench.bus` for the
plugin, python-canopen for `tools/update.py`.

## CANdidate side (this session, done)

1. `tools/od_export.py` writes the EDS into `bench/plugin/cob_candidate/eds/`;
   `bench/eds/` is gone.
2. `tools/update.py` runs `cob_candidate.download` through a python-canopen
   link (block transfer) and checks the file with `cob_candidate.image`
   before it touches the bus.
3. `tests/fake_node.py` behaves like the BL for block and segmented
   downloads: header check, flash status, identity objects, rollback
   option. The plugin's virtual-bus tests use it.
4. CI runs `tests` and `bench/plugin/tests` and builds the wheel.

## System test cases

Download: TC9101 to TC9107 (good update from the FW and from the BL, same
version again, wrong project, cut image, stop in the middle followed by a
good update or by the start of the FW installed before). The cases for the other functions, TC9110 to TC9164, are
listed in [testing.md](../testing.md).

## Acceptance

- [x] Update from the Bench UI works from FW and from BL state (2026-12-14:
      the SWDL function started through the HTTP API with the call of its
      Start button; both times 0.6.0 ran afterwards with the file's CRC).
- [x] Panels read and write the listed objects on both identities
      (2026-12-14: all 7 FW and 5 BL boxes read in full; LED, heartbeat, SDO
      delay and program control written, the LED read back over SDO).
- [x] All automated system test cases green in one report (2026-12-14, Bench
      1.0.206, plugin 0.4.0: 31 cases). The three operator cases run only
      when a change touches what they check (owner, 2026-12-14; see
      [testing.md](../testing.md)).
- [x] `bench/README.md` is enough to set up a fresh Bench (read against the
      bench on the development machine, 2026-12-14; not tried on a second
      machine).

Before the acceptance run: part 1 of [M9](M9-wifi-ota.md), the second FW slot
(decided 2026-12-13, done 2026-12-14), so that 1.0.0 has its final flash
layout and the run covers it.

## As built (so far)

- Plugin `cob-candidate` 0.5.0, needs `canopen-bench>=1.0.206` (identity read
  again after a boot-up, demo hooks know their devices, the node's own abort
  is reported; a boot-up answers one `wait_for`, `expect_emcy` hears an EMCY
  that is cleared at once, a string object compares as characters; the
  bootloader's object list builds). Modules: `image`, `download` (shared with `tools/update.py`),
  `swdl`, `steps` (`candidate.download` for the negative cases, `candidate.wait_app`), `demo`,
  `plugin`; two panels with named command values, test cases TC9101 to TC9164.
- Demo mode of the Bench: TC9101 to TC9104 and TC9106 pass; TC9105 and
  TC9107 (stop at 50 %) need a bus that transfers in pieces. Against the simulated node on
  the virtual bus: update from FW and BL, slow image check, wrong CRC,
  refused image, stop at 50 % followed by a good update.
- Self test in loopback (step 43): a segmented download of 270 kB takes
  41 s; the BL answers the last segment after the image check, 112 ms later.
- The stop from the Bench ends the transfer short (python-canopen sends the
  last segment) instead of an SDO abort; the BL answers 0x06070013 and sets
  0x1F57 = 0x02.
- On a real bus (2026-12-10, Bench 1.0.205): all 30 cases without an operator
  pass in one report, TC9123, TC9145 and TC9146 in runs of their own; the time
  of a download there is in [bench/README.md](../../bench/README.md). TC9105
  stops after 128312 bytes with 0x1F57 = 0x02, and the good update after it
  runs.
