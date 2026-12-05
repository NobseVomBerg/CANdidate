# M5 – CANopen Bench integration

**Goal:** CANopen Bench updates the node with its own download function
(SWDL), shows object panels for BL and FW, and runs the update system tests.

**Needs:** M4 and the Bench details recorded in [testing.md](../testing.md)
during M2.

This file is a sketch until the Bench plugin interface has been read. Replace
the sketch with exact files and steps at the start of the milestone.

## Files (planned)

| Path | Content |
|---|---|
| `bench/plugin/` | SWDL plugin: the update sequence of `tools/update.py` in the Bench's plugin form |
| `bench/panels/` | object panels: FW (LED, device info), BL (program control, flash status, device info) |
| `bench/tests/05_swdl.yaml` | update system tests including negative tests |
| `bench/README.md` | how to install plugin, EDS files, panels and tests into a Bench |

## Steps

1. Read the plugin interface in the Bench repository (download protocols are
   delivered there as vendor plugins). If a question cannot be answered from
   the code, ask the Bench sessions instead of guessing.
2. Write the plugin. Keep the sequence identical to `tools/update.py`; shared
   logic belongs in one Python module used by both, if the plugin form allows.
3. Panels for both EDS files.
4. System tests: good update, same version again, wrong project, truncated
   file, abort in the middle followed by a good update, update started while
   the node is already in the BL.
5. Run everything against a locally started Bench; keep trace and HTML report
   of the final run out of the repo, link nothing that is machine-specific.

## Acceptance

- [ ] Update from the Bench UI works from FW and from BL state.
- [ ] Panels read and write the listed objects on both identities.
- [ ] `05_swdl` and all earlier test files green in one report.
- [ ] `bench/README.md` is enough to set up a fresh Bench.
