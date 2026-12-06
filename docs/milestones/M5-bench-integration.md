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
  below `bench/` (not in `bench/eds/`) and commits nothing. This session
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
| `describe_firmware` | magic 0xE9 and app descriptor; `None` for an image that is not `candidate_fw` or is larger than 0x200000 |
| EDS | both files in the package |
| Panels | FW: LED, device info, fault injection, store / restore. BL: program control, flash status, device info |
| Flows | buttons only, e.g. "to the bootloader", "factory settings" |
| System tests | one case per file `TC<id>_<name>.yaml` in the package (`testcase_dirs()`); negative cases with plugin steps `candidate.<key>` |
| Demo mode | `DemoHook` for 0x1018, 0x1008, 0x100A and 0x1F50/51/56/57 per state; boot-up by `bus.queue_raw` |

The download sequence is one module in the package, written against a small
interface (read, write, download, wait). Two adapters: `bench.bus` for the
plugin, python-canopen for `tools/update.py`.

## CANdidate side (this session)

1. `tools/od_export.py` writes the EDS into the package; `bench/eds/` goes
   away (one place per file).
2. `tools/update.py` and `tests/test_update.py` use the shared module.
3. `tests/fake_node.py` serves block and segmented downloads like the real BL
   (done). It stays in `tests/` unless the plugin needs it in the package.

## System test cases

Good update from the FW and from the BL state, same version again, wrong
project, truncated file, abort in the middle followed by a good update.

## Acceptance

- [ ] Update from the Bench UI works from FW and from BL state.
- [ ] Panels read and write the listed objects on both identities.
- [ ] All system test cases green in one report.
- [ ] `bench/README.md` is enough to set up a fresh Bench.

## Measured before M5

Self test in loopback (step 43): a segmented download of 270 kB takes 41 s;
the BL answers the last segment after the image check, 112 ms later. On the
bus with a USB adapter each segment takes longer.
