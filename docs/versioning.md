# Versioning

Four version numbers, all `major.minor.patch`.

| Version | Source of truth | Identifies |
|---|---|---|
| FW version | `firmware/version.txt` | the firmware app image |
| BL version | `bootloader_app/version.txt` | the bootloader app image |
| Plugin version | `bench/plugin/pyproject.toml` | the CANopen Bench plugin wheel; raised with every change of the plugin, independent of BL and FW |
| Project version | git tag `vX.Y.Z` | one state of the whole repo (docs, tools, Bench files, both apps) |

## App versions (BL, FW)

- ESP-IDF reads `version.txt` in the project folder into the app descriptor
  (`esp_app_desc_t.version`; confirmed in M1). Nothing else defines a version:
  no constant in code, no value typed into an OD file.
- From the app descriptor the node fills:
  - 0x100A (software version) as the string `major.minor.patch`
  - 0x1018:03 (revision) and 0x2000:02 / :03 as
    `major << 16 | minor << 8 | patch`; minor and patch are 0..255
- BL and FW count independently. The BL changes rarely; a FW update never
  changes the BL version.
- When to raise:
  - **patch:** a fix; behaviour on the bus and the OD are unchanged
  - **minor:** new or changed behaviour, OD or EDS; raise it together with the
    EDS file version (`fileVersion` of the app's `.xdd`, which CANopenEditor
    writes to `FileVersion`; it keeps `FileRevision` at 1)
  - **major:** an update path breaks (new flash layout, incompatible
    persistence schema, changed download protocol)
- Raise the number in the same commit as the change. Two different images
  of the same board and setup never carry the same version.

## Project version (tags)

- A tag `vX.Y.Z` on `main` marks a state worth naming. Annotated tag, pushed
  to GitHub. A GitHub Release is optional and created only on request.
- Every tag gets a section in [CHANGELOG.md](../CHANGELOG.md) that names the
  BL and FW version it contains.
- From M4 on, a tagged state should have its two images attached to the
  release, so a node can be updated without a toolchain. An image contains the
  pins of its board, so the file name carries version and board:
  `candidate_fw_<version>_<board>.bin`, `candidate_bl_<version>_<board>.bin`.
  The FW of a setup is a variant of the same version, like a board, and adds
  the setup: `candidate_fw_<version>_<board>_<setup>.bin`.

## Planned numbers

| State | Project | BL | FW |
|---|---|---|---|
| Planning (docs only) | 0.0.1 | 0.0.1 | 0.0.1 |
| M2 done (FW with LED, PDO, LSS) | 0.2.0 | 0.0.1 | 0.1.0 |
| M3 done (BL app, boot chain) | 0.3.0 | 0.1.0 | 0.2.0 |
| M4 done (program download) | 0.4.0 | 0.2.0 | 0.3.0 |
| M6 blocks A, B, C, E (store/restore, fault injection, factory data, CI) | 0.5.0 | 0.3.0 | 0.4.0 |
| M6 block D (app rollback) | 0.6.0 | 0.4.0 | 0.5.0 |
| M9 part 1 (second FW slot) | 0.7.0 | 0.5.0 | 0.6.0 |
| M5 done (Bench integration, all system tests green) | 1.0.0 | 1.0.0 | 1.0.0 |
| M7 steps 1–5 (setups, module mask, CANopen on core 1) | – | 1.0.0 | 1.1.0 |
| M8 display module, setup `tft` (EDS file version 3) | – | 1.0.0 | 1.2.0 |
| M8 display drawn at 40 MHz, page change without a clear | – | 1.0.0 | 1.2.1 |
| Port: the mainline counts whole ticks (heartbeat 1000 ms, not 1001) | – | 1.0.1 | 1.2.2 |

The table is a guide: the rules above decide, and a number is never reused.

After 1.0.0 the module milestones M7, M8 and part 2 of M9 raise minor
versions. The second FW slot ([M9](milestones/M9-wifi-ota.md) part 1) comes
before 1.0.0, so 1.0.0 has the final flash layout.
