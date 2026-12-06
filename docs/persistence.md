# Persistent data

Section 4 of [architecture.md](architecture.md) in full.

NVS, accessed only through `components/candidate_common` (same code and schema
in BL and FW).

| Partition / namespace | Key | Type | Default | Written by |
|---|---|---|---|---|
| `fctry` / `fct` | `hw_variant` | u16 | board profile | production flash |
| `fctry` / `fct` | `serial` | u32 | low 32 bits of base MAC | production flash |
| `nvs` / `cfg` | `schema` | u8 | 1 | first start |
| `nvs` / `cfg` | `node_id` | u8 | 0x10 | LSS store |
| `nvs` / `cfg` | `bitrate` | u16 (kbit/s) | 500 | LSS store |
| `nvs` / `cfg` | `led_state` | u8 | 0 | FW, on change |
| `nvs` / `cfg` | `od_fw`, `od_bl` | blob | none | 0x1010 "save" of that app |
| `nvs` / `upd` | `fw_crc` | u32 | 0 | BL, after download |
| `nvs` / `upd` | `fw_state` | u8 | 0 = none | BL (1 = valid, 2 = invalid) |

- A missing `fctry` partition or key is not an error: the default applies.
  `tools/make_fctry.py` builds the image, `flash_all.py --fctry` writes it.
- `od_fw` / `od_bl`: the `OD_PERSIST_COMM` structure of the app behind a
  header (layout number, length). The layout number is a CRC-32 of the
  structure definition, written by `tools/od_export.py`; a block with another
  layout or length is ignored. It is loaded before anything else writes OD
  values.
- 0x1011 "load" erases the whole namespace `cfg`, not `upd` and not `fctry`.
- BL and FW version are not stored. They are read from the image headers
  (`esp_app_desc_t`) of `factory` and `ota_0`.
- `led_state` is written at most once per 2 s after the last change (flash
  wear). The FW restores it at start.
- A schema change increments `schema` and adds a migration step.
