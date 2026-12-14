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
  The sources compile only when the module is on, and the requirements are
  `PRIV_REQUIRES` only: ESP-IDF ignores them for a component without
  sources, so the reference FW, whose `firmware/main` requires every
  module, links as without the modules.
- **FW only:** the BL never takes a module; it stays the small CAN rescue app.
- **Pins** come from the board profile like every other pin
  ([hardware.md](../hardware.md)); a module adds its own symbols.
- **Setups:** `setups/<name>.defaults` switches modules on
  (`CONFIG_CANDIDATE_<MOD>_ENABLE=y`, one line each) and sets their options,
  but no pins; a module option never ends in `_ENABLE`. Names: lower case,
  digits, `_`, not `selftest`. Build in `firmware/` with
  `idf.py -B build_<setup> -D SDKCONFIG=build_<setup>/sdkconfig -D BOARD=<board> -D SETUP=<setup> build`;
  `cmake/candidate.cmake` refuses another folder or sdkconfig, because an
  sdkconfig keeps its values. `flash_all.py --setup <name>` does the same.
  The setup `tft` (the display) proves the setup path.
- **Hooks:** `firmware/main/modules.c` calls the hooks of each enabled module,
  one `#if CONFIG_CANDIDATE_<MOD>_ENABLE` block per module and hook:
  `modules_init()` before the stack starts (OD extensions, the module's task),
  `modules_on_comm_reset()` after every communication reset (OD locked), the
  NMT state callback (mainline task) and `modules_on_1ms()` (1 ms task, OD
  locked). A module that measures runs its own task instead. One more block
  at the top includes the module's header and checks `OD_MOD_<MOD>` of
  `od_layout.h`, so a build whose OD does not fit its modules stops.
- **OD per setup:** `tools/od_export.py firmware` writes the reference OD and
  the OD of every setup (`--setup <name>`: one setup). It merges the base
  `firmware/od/candidate_fw.xdd` with the fragment of each module of the setup
  and writes `setups/<name>/od/` (`OD.c`, `OD.h`, `od_layout.h`) and
  `bench/plugin/cob_candidate/eds/candidate_fw_<name>.eds`. Generated files
  are committed; `od_layout.h` names the XDD they came from (`OD_XDD_CRC`) and
  the modules (`OD_MOD_<MOD>`), and the host tests compare both.
- **Fragment:** `components/mod_<name>/od/<name>.xdd`, an XDD of CANopenEditor
  that holds only the module's objects, each complete: data type (record,
  array), parameters, object list entry. Header, identity and the rest come
  from the base. A fragment may replace an object the base has disabled
  (TPDO2: copy it from the base, drop `CO_disabled`); an object in use in the
  base or in two fragments, or a disabled one in a fragment, stops the export.
- **Module mask:** 0x2000:05 (u32, read only), one bit per module of the
  build; the bit is the column below and `MODULE_BIT_<MOD>` in
  `firmware/main/modules.h` (the host tests compare both). Plugin and system
  tests read it and skip what is missing.
- **EDS on the device:** the FW embeds the EDS of its setup and serves it in
  0x1021 (store EDS); 0x1022 tells its format (0 = ASCII). The EDS is the
  description of the build, not its current values.
- **Shared buses:** one component per bus, `components/bus_i2c` (M7) and
  `bus_spi` (M8), FW only like the modules. It opens the bus once on the
  pins of the board profile; modules attach their devices. A module selects
  the bus in its Kconfig (`select CANDIDATE_BUS_I2C`) and lists the driver
  (`esp_driver_i2c`) in its own `PRIV_REQUIRES`; without such a module the
  bus compiles nothing. Not part of `candidate_common`: the BL links that,
  and a new requirement there would change the BL image.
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

`display` is built ([display.md](display.md)); the others are planned. A
module gets its doc file `<name>.md` when its work starts.
