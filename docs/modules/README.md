# Modules

Optional functions of the FW (sensors, displays, WiFi …) live in this
repository as modules. A build takes only the modules its setup names; the
default build has none and stays the reference node of M1 to M6. Planned in
[M7](../milestones/M7-module-system.md) (the system and a first module),
[M8](../milestones/M8-display-motion.md) and
[M9](../milestones/M9-wifi-ota.md).

## Rules

- **Component:** `components/mod_<name>/` with `CMakeLists.txt`, `Kconfig`
  (`CANDIDATE_<MOD>_ENABLE`, default n), the sources and `od/<name>.xdd`, the
  OD fragment. One doc per module, made from [_template.md](_template.md).
- **FW only:** the BL never takes a module; it stays the small CAN rescue app.
- **Pins** come from the board profile like every other pin
  ([hardware.md](../hardware.md)); a module adds its own symbols.
- **Setups:** `setups/<name>.defaults` switches modules on and sets their
  options, but no pins. Build with `-D BOARD=<board> -D SETUP=<name>` in a
  build folder of its own (`build_<setup>`, own `sdkconfig`);
  `flash_all.py --setup <name>` does the same.
- **Hooks:** `firmware/main/modules.c` calls `mod_<name>_init()` and the other
  hooks (NMT state, reset communication) of each enabled module, one
  `#if CONFIG_CANDIDATE_<MOD>_ENABLE` block per module.
- **OD per setup:** `tools/od_export.py firmware --setup <name>` merges the
  base `firmware/od/candidate_fw.xdd` with the fragments of the setup and
  writes `setups/<name>/od/` (`OD.c`, `OD.h`, `od_layout.h`) and
  `bench/plugin/cob_candidate/eds/candidate_fw_<name>.eds`. Generated files
  are committed, as today.
- **Module mask:** 0x2000:05 (u32, read only), one bit per module of the
  build. Plugin and system tests read it and skip what is missing.
- **EDS on the device:** the FW embeds the EDS of its setup and serves it in
  0x1021 (store EDS); 0x1022 tells its format (0 = ASCII). The EDS is the
  description of the build, not its current values.
- **Shared buses:** `candidate_common` opens I2C and SPI (`bus_i2c`,
  `bus_spi`, pins in the board profile); modules attach their devices.
- **Tasks:** the CANopen tasks run on core 1. Module tasks run at priority 4
  or lower and never block an OD access. WiFi and lwIP run on core 0.
- **Profile objects first:** CiA 401 where it fits (digital inputs 0x6000,
  analog inputs 0x6401 with 16 bit and 0x6402 with 32 bit), manufacturer
  objects in the module's own range.
- **Parameters** that are OD objects go into the storage group
  `PERSIST_COMM`, so 0x1010 saves and 0x1011 clears them. Other data uses the
  namespace `mod_<name>`, which 0x1011 clears as well.
- **Tests:** system test cases in the module's range (written by the Bench
  session), host tests for pure logic. CI builds every setup.

## Modules

| Module | Function | Mask bit | OD | Test cases | Milestone |
|---|---|---|---|---|---|
| `climate` | temperature and air pressure (BMP085), humidity with a later chip; I2C | 0 | 0x6401:01, 0x6402:01, 0x2200 | TC92xx | M7 |
| `motion` | motion detector (PIR), GPIO | 1 | 0x6000:01, 0x2300 | TC93xx | M8 |
| `display` | OLED or colour display, panel chosen in Kconfig | 2 | 0x2400 | TC94xx | M8 |
| `wifi` | WiFi station, OTA over WiFi | 3 | 0x2500–0x2502 | TC95xx | M9 |
| `logger` | value logger: the values of a build as CSV on an SD card, SPI | 4 | 0x2600–0x2601 | TC96xx | M8 |

All five are planned. A module gets its doc file `<name>.md` when its work
starts.
