# M6 – Template features

**Goal:** the project is a usable starting point for other devices and a
useful device under test for CANopen Bench.

**Needs:** M5. Each block below is independent and can be done alone.

## Blocks

### A. Store / restore (0x1010, 0x1011)

- 0x1010:01 "save" writes the communication parameters that are not persisted
  yet (heartbeat time, PDO parameters) to `nvs` / `cfg`.
- 0x1011:01 "load" erases namespace `cfg` (not `fctry`, not `upd`); defaults
  apply after the next reset.
- Files: `components/candidate_common/storage.c/.h`, both ODs.

### B. Fault injection (FW only)

Record 0x2100, for testing a master or the Bench:

| Sub | Name | Effect |
|---|---|---|
| 01 | Trigger emergency | write error code → one EMCY with that code |
| 02 | Heartbeat pause | ms without heartbeat, then normal again |
| 03 | SDO delay | ms added to every SDO server response |
| 04 | Bus-off | write 1 → provoke bus-off (if the driver allows it) |

Values are never persisted. Files: `firmware/main/app_fault.c/.h`, FW OD.

### C. Factory data

- `tools/make_fctry.py`: builds the `fctry` NVS image (hardware variant,
  serial) with the IDF NVS partition generator; `flash_all.py --fctry` flashes
  it.

### D. App rollback (optional)

- `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`: the FW confirms itself once it
  reaches NMT pre-operational; without confirmation the next reset returns to
  the BL. Do it only if the check in architecture.md §2 shows it works with
  one OTA slot.

### E. CI

- GitHub Actions with the `espressif/idf` container: build BL and FW for every
  file in `boards/`, run the host tests, upload the two `.bin` files.

### F. Module template

- Write the first real module after [modules/_template.md](../modules/_template.md)
  to prove the template; adjust the template where it did not fit.

### G. README

- Root `README.md`: quick start (wire, flash, update), links into `docs/`,
  German summary.

## Acceptance

- [ ] Each finished block has its system test in `bench/tests/06_template.yaml`
      (or a host test where no bus is involved) and is listed as done here.
- [ ] A fresh clone builds and flashes with the commands from the README alone.
