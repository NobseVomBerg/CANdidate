# M6 – Template features

**Goal:** the project is a usable starting point for other devices and a
useful device under test for CANopen Bench.

**Needs:** M4. Each block is independent. Blocks A, B, C and E are done before
M5 and accepted by the self test; their system tests follow with M5.

Versions with A and B: BL 0.3.0, FW 0.4.0; with D: BL 0.4.0, FW 0.5.0.

## A. Store / restore (0x1010, 0x1011), both apps

- OD: 0x1010 and 0x1011 enabled with sub 00 and 01 only (u32, rw, RAM group,
  value 1 = "saves / restores on command").
- CANopenNode `storage/CO_storage.c` is compiled in (`CO_CONFIG_STORAGE`
  enabled); `CO_storage_entry_t` is defined in `CO_driver_target.h`. One entry:
  the whole `OD_PERSIST_COMM` structure.
- `components/co_port_esp32/co_store.c/.h`:
  - `co_store_load()`: called by the app right after `persist_init()`, before
    anything writes OD values. Copies the stored block into `OD_PERSIST_COMM`
    if it exists and its header fits.
  - `co_store_init(CO_t *co)`: called by `co_app_start()` after `CO_new()`;
    registers 0x1010 / 0x1011.
  - 0x1010:01 = "save": writes the block. 0x1011:01 = "load": erases the whole
    namespace `cfg` (also node-ID, bitrate, LED state and the block of the
    other app; not `fctry`, not `upd`). Defaults apply after the next reset.
- Block in `nvs` / `cfg`: key `od_fw` or `od_bl`, 8-byte header (u32 layout,
  u32 length) plus the structure. A block with another layout or length is
  ignored.
- Layout number: `tools/od_export.py` writes `<app>/od/od_layout.h` with
  `OD_PERSIST_COMM_LAYOUT` = CRC-32 of the text of the `OD_PERSIST_COMM_t`
  definition in the generated `OD.h` (whitespace collapsed). Saved parameters
  therefore survive an update as long as the structure is unchanged.
- `candidate_common/persist`: `persist_set_block`, `persist_get_block`,
  `persist_erase_cfg`.

## B. Fault injection (FW only), record 0x2100

The four sub-objects and their effect are in
[object-dictionary.md](../object-dictionary.md). Implementation:

- `firmware/main/app_fault.c/.h`: OD extension on 0x2100, `app_fault_on_1ms`
  and `app_fault_on_comm_reset` as the `co_app` hooks.
- 01 uses error status bit 0x40 (manufacturer range); an active injected
  error is reset before a new one is reported.
- 02 sets `NMT->HBproducerTime_us` to 0 and restores it from 0x1017.
- 03: `co_port_set_rx_delay(ident, ms)` in the driver; the RX dispatch task
  sleeps before it hands a frame with that identifier to the stack. All
  reception waits meanwhile, so it is not for block transfers.
- 04: `co_port_force_bus_off()` in the driver connects the TWAI RX signal to
  constant recessive, 100 ms after the write (the SDO answer goes out first).
  Every transmitted bit then is a bit error. At bus-off the driver reconnects
  RX before it starts the recovery, or after 2 s if the node sent nothing.

## C. Factory data

- `tools/make_fctry.py --hw-variant <n> --serial <n> [-o build/fctry.bin]`:
  builds the `fctry` NVS image (namespace `fct`, keys `hw_variant` u16 and
  `serial` u32) with the IDF NVS partition generator. A value that is left
  out is not written, so its default applies.
- `tools/flash_all.py --fctry <file>` writes it to 0x290000. Without the
  option the partition is left alone; `--erase` empties it.
- Both apps log hardware variant and serial at start.

## E. CI

`.github/workflows/build.yml`: container `espressif/idf:v6.1.1`; builds BL and
FW for every board profile in `boards/` (not `selftest.defaults`) and uploads
the images as `candidate_<app>_<version>_<board>.bin`.
`.github/workflows/tests.yml` runs the host tests
([testing.md](../testing.md)).

## D. App rollback

A FW that starts but never gets its CANopen stack running is replaced by the
BL at the next reset. It works with one OTA slot: the IDF bootloader marks an
unconfirmed image as aborted and then has no valid selection, so it starts
`factory` (checked in `bootloader_utility.c` of IDF v6.1.1). With two FW slots
([M9](M9-wifi-ota.md) part 1) the previous FW takes its place if there is one.

- `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` in `cmake/common.defaults`.
- BL: 0x1F51 = 1 selects `ota_0` as before; the IDF marks it "new", the IDF
  bootloader "pending" at the first start.
- FW: `co_app` gets the hook `on_running` (after `CO_CANsetNormalMode`, each
  communication reset). The FW calls `fwstate_confirm_fw()` there: if the
  running image is pending it is marked valid, otherwise nothing is written.
- BL at start: `fwstate_fw_rolled_back()` (state of `ota_0` is "aborted")
  counts like a rejected image: `fw_state` invalid, emergency 0x6200,
  0x1F57 = 0x02, start refused until a new download or a clear.
- FW: an image that is still pending 10 s after the start restarts by itself
  (`confirm_timeout` in `main.c`). Without it a FW whose CANopen start failed
  would stay alive and never be replaced.
- An image selected by `flash_all.py` has no state and is never rolled back.
- Versions: BL 0.4.0, FW 0.5.0.

## G. README quick start

`README.md` has a quick start (2026-12-11): wire as in the picture and
[hardware.md](../hardware.md), clone with the submodule, flash with
`tools/flash_all.py`, update over CAN with `tools/update.py` and an image from
`firmware/build/` or a release. It links to the docs instead of repeating them.

## Moved to M7

- **F. Module template:** the first real module and the update of
  [modules/_template.md](../modules/_template.md) are part of
  [M7](M7-module-system.md).

## Self test (FW, after step 33)

| Step | Checks |
|---|---|
| 34 fault: emergency | 0x2100:01 = 0xFF10 → EMCY 0xFF10, 0x1001 bit 7, 0x1003:01; write 0 → EMCY 0x0000, bit clear |
| 35 fault: heartbeat pause | 0x2100:02 = 2500 → next heartbeat after about 2500 ms, then period 1000 ms |
| 36 fault: sdo delay | 0x2100:03 = 200 → an SDO read takes 200..400 ms; 10001 refused; 0 → fast again |
| 37 fault: bus-off | 0x2100:04 = 1 → silence, then EMCY 0x8140 and heartbeat within 5 s; with the heartbeat off: no bus-off, the node answers again after 2.6 s |
| 38 store parameters | wrong signature refused; 0x1017 = 400, LED on and stored, "save"; restart |
| 39 stored parameters | after restart heartbeat 400 ms, 0x1017 = 400; "load"; restart |
| 40 defaults restored | heartbeat 1000 ms, LED state 0, node-ID 0x10; `SELFTEST PASS` |
| 41 fw pending, not confirmed | (after step 21) FW started by the BL with the confirmation switched off: image state pending, and the other FW slot holds no valid image; the FW restarts by itself after 10 s |
| 42 rollback to bl | no previous FW: the BL runs, image state aborted (the image itself intact), emergency 0x6200, 0x1F57 = 0x02, `fw_state` invalid, start refused. With a previous FW the rollback ends there: steps 44 to 46 in [M9](M9-wifi-ota.md) |

## Acceptance

- [x] Both apps build without warnings from own code, normal and self test.
- [x] Self test: all 42 steps ok.
- [x] Factory data: an image from `make_fctry.py` changes 0x2000:01 and
      0x1018:04 (seen in the start log).
- [x] CI run on GitHub is green.

On a real bus (2026-12-10): TC9150 to TC9152 and TC9160 to TC9164 pass,
bus-off and recovery (TC9163) included.

## As built

- Self-test steps 34 to 40 pass. Provoked bus-off in loopback: EMCY 0x8140
  597 ms after the write, then heartbeat in state pre-operational (0x7F).
- The bus-off needed a fix in the driver: the stack reported it while the node
  could not send, so the EMCY was lost. The driver now reports it after the
  recovery ([architecture.md](../architecture.md) §5).
- The stored block of the FW is 172 bytes plus the header. "save" writes NVS
  inside the SDO write (measured in M1: no frame is lost during NVS writes).
- Factory data on the board: variant 7 and serial 0xC0FFEE01 from the image,
  variant 1 and the MAC serial again after `--erase`.
- CI: the first run on GitHub was green and uploaded both images.
- Rollback: steps 41 and 42 pass. The unconfirmed FW restarted by itself
  10.3 s after its start; the IDF bootloader then logs only `Defaulting to
  factory image`. The IDF bootloader grew to 0x6b60 of 0x7000 bytes.
- The SDO delay lasts one tick more than asked for: a FreeRTOS delay of n
  ticks can end one tick early, and step 36 once measured 199 ms.
