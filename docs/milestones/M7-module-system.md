# M7 – Module system and the first module

**Goal:** a build takes optional modules, chosen by a setup file. The first
module, a temperature and air pressure sensor on I2C (Bosch BMP085), runs on
a real bus. The default build stays the reference node.

**Needs:** M6 (its block F moved here). The rules this milestone builds are
in [modules/README.md](../modules/README.md).

## Decisions

- One OD per setup, made from the base XDD and the module fragments.
  Rejected: all module objects in the one OD. The EDS would list objects
  without code behind them, and PDOs could map objects that do nothing.
- The FW carries the EDS of its setup in 0x1021. How the Bench gets the EDS
  of a setup (reading 0x1021, or a choice by the module mask in the plugin)
  is settled with the Bench session in step 8.
- The CANopen tasks move to core 1 now, before any module adds load.
- First sensor (owner, 2026-12-13): the Bosch BMP085 at hand, temperature
  and air pressure, I2C address 0x77; the BMP180 takes the same driver. The
  chip is a Kconfig choice of `mod_climate`; humidity chips (SHT3x, AHT20,
  BME280) become further drivers when one is at hand.

## Files

| Path | Content |
|---|---|
| `cmake/candidate.cmake` | `SETUP` appends `setups/<SETUP>.defaults` |
| `setups/climate.defaults` | `CONFIG_CANDIDATE_CLIMATE_ENABLE=y`, `CONFIG_CANDIDATE_CLIMATE_BMP085=y` |
| `tools/od_export.py` | `--setup <name>`: merge the fragments, write `setups/<name>/od/` and the EDS |
| `tools/flash_all.py` | `--setup <name>`, build folder `build_<setup>` |
| `components/candidate_common/bus_i2c.c/.h` | one I2C master bus; pins `CANDIDATE_PIN_I2C_SDA/SCL` |
| `components/co_port_esp32/co_app.c` | tasks pinned to `CANDIDATE_CO_CORE` (default 1) |
| `components/co_port_esp32/Kconfig` | `CANDIDATE_CO_CORE`: FW 1, BL -1 |
| `firmware/main/modules.c/.h` | hooks of the enabled modules |
| `firmware/od/candidate_fw.xdd` | 0x2000:05 module mask, 0x1021, 0x1022 |
| `components/mod_climate/` | BMP085 driver (chip chosen in Kconfig), task, `od/climate.xdd` |
| `docs/modules/climate.md` | made from the template |
| `docs/modules/_template.md` | adjusted: fragment, setup, mask bit, test range |
| `.github/workflows/build.yml` | one build per setup |
| `components/candidate_common/project_include.cmake` | size check of each app against its own partition |
| `<app>/config/co_config_app.h` | moved from `<app>/od/`: a setup's OD folder holds generated files only |
| `setups/empty.defaults` | setup without modules: proves the setup path |

## Steps

1. Setup mechanism with an empty setup. The default build must not change
   (same OD, same EDS, same image apart from the build date). **Done.**
2. Size check: today every app is checked against `factory` (512 kB,
   [architecture.md](../architecture.md) §3). Point the FW's check at its own
   slot, so a FW with modules may grow past 512 kB. **Done.**
3. 0x2000:05 and `modules.c`; FW minor version up (new OD object). **Done:** FW 1.1.0.
4. `od_export.py --setup`: merge, generate, commit the generated files. **Done.**
5. CANopen tasks on core 1. The TWAI driver is installed from a task on core
   1, so its interrupt runs there too. Heartbeat timing unchanged (TC9113,
   `trace_timing` of the Bench). **Done** (FW; the BL keeps its tasks unpinned).
6. `bus_i2c`, then `mod_climate` with the BMP085 driver: temperature in
   0x6401:01 (0.01 °C), air pressure in 0x6402:01 (Pa, the 32-bit analog
   input of CiA 401), both in TPDO2, period in 0x2200:02, status in
   0x2200:03, an EMCY when the sensor stops answering. A humidity chip later
   adds 0x6401:02 (0.01 %RH).
7. 0x1021 / 0x1022: embed the EDS of the setup, format 0 (ASCII) first.
8. Bench session ("Vendor-Plugin lokal"): EDS of a setup, test cases TC92xx,
   skip by the module mask.
9. Docs: `climate.md`, the template, the I2C pins in hardware.md.

## Acceptance

- [ ] Default build: OD and EDS unchanged apart from 0x2000:05, 0x1021 and
      0x1022; all system tests still green.
- [ ] Setup `climate` builds without warnings; CI builds every setup.
- [ ] On the bus: temperature and air pressure by SDO and by TPDO, plausible
      (room temperature; air pressure against a nearby weather station).
- [ ] Sensor unplugged → EMCY, status "no answer"; plugged in again → the
      values come back by themselves.
- [ ] Heartbeat timing with the module running is the same as without it.
- [ ] The EDS read from 0x1021 equals the generated file of the setup.
