# Object dictionaries

Two ODs: `bootloader_app/od/candidate_bl.xdd` and `firmware/od/candidate_fw.xdd`.

## Tooling

- The `.xdd` is the source. Edit it with the CANopenEditor GUI (v4.2.3,
  `C:\Programs\CANopenEditor` on the development machine) or directly as XML.
  Do not go through an EDS import: it loses CANopenNode's count labels.
- `python tools/od_export.py <app>` runs the editor's CLI (`EDSSharp.exe`,
  path in `CANOPENEDITOR_CLI`) and writes `OD.c` / `OD.h` next to the `.xdd`
  and the EDS to `bench/eds/`. Generated files are committed and never edited
  by hand.
- Unused objects of the DS301 profile stay in the `.xdd` with the editor's
  disabled flag.

## Identity (0x1018)

| Sub | BL | FW |
|---|---|---|
| 01 Vendor-ID | 0 | 0 |
| 02 Product code | 0x43440002 | 0x43440001 |
| 03 Revision | BL version, coded as in [versioning.md](versioning.md) | FW version, same coding |
| 04 Serial | `serial` from persistence | same |

- Vendor-ID 0 until a CiA vendor ID exists.
- The product codes differ on purpose: CANopen Bench assigns EDS files by
  0x1018. The LSS address therefore differs between BL and FW in the product
  code; the serial number keeps it unique.
- Revision and serial are filled at start, not fixed in the OD file.

## Objects

| Index | Name | BL | FW | Note |
|---|---|---|---|---|
| 0x1000 | Device type | 0 | 0x00020191 | FW: CiA 401, digital outputs |
| 0x1001 | Error register | x | x | |
| 0x1003 | Pre-defined error field | – | x | |
| 0x1008 | Device name | x | x | `CANdidate BL` / `CANdidate FW` |
| 0x1009 | Hardware version | x | x | from `hw_variant` |
| 0x100A | Software version | x | x | from the app descriptor |
| 0x1014 | COB-ID EMCY | x | x | |
| 0x1015 | Inhibit time EMCY | – | x | |
| 0x1017 | Producer heartbeat time | x | x | default 1000 ms |
| 0x1018 | Identity | x | x | see above |
| 0x1200 | SDO server | x | x | block transfer enabled |
| 0x1400 / 0x1600 | RPDO1 comm / mapping | – | x | maps 0x6200:01 |
| 0x1800 / 0x1A00 | TPDO1 comm / mapping | – | x | no mapping, for modules |
| 0x1F50:01 | Program data | x | – | DOMAIN, write only |
| 0x1F51:01 | Program control | x | x | see below |
| 0x1F56:01 | Program software identification | x | x | `fw_crc` |
| 0x1F57:01 | Flash status identification | x | – | see below |
| 0x2000 | Device info | x | x | see below |
| 0x6200:01 | Write output 8-bit | – | x | bit 0 = LED, rw |

Added in M6: 0x1010 / 0x1011 (store / restore) and the fault-injection objects.

### 0x1F51 Program control (u8)

| Value | BL | FW |
|---|---|---|
| read | 0 (stopped) | 1 (started) |
| write 0 (stop) | no effect | erase `otadata`, restart into BL |
| write 1 (start) | verify image, select `ota_0`, restart; abort if invalid | no effect |
| write 2 (reset) | restart, selection unchanged | restart |
| write 3 (clear) | invalidate `ota_0`, erase `otadata`, `fw_state` = none | abort |

### 0x1F57 Flash status identification (u32)

Value = error code << 1 | busy bit. Bit 0 = 1 while a download or flash
operation is in progress. Error code in bits 1..7:
0 = no error (valid program), 1 = no valid program, 2 = data format unknown,
3 = data format error or CRC error, 4 = flash not cleared before write,
5 = flash write error, 6 = general address error, 7 = flash secured,
63 = unspecified error. The coding matches Zephyr's CANopen program download
module; CiA 302-3 itself was not available.

### 0x2000 Device info (record, read only)

| Sub | Name | Type |
|---|---|---|
| 01 | Hardware variant | u16 |
| 02 | BL version | u32 (revision coding) |
| 03 | FW version | u32, 0 if no valid FW |
| 04 | Running app | u8: 1 = FW, 2 = BL |

## LED behaviour

- FW: LED = bit 0 of 0x6200:01, writable by SDO and RPDO1. The value is
  persisted (`led_state`) and restored at start.
- BL: the LED blinks at 2 Hz as the bootloader indicator, 10 Hz during a
  download.
