# Module: <name>

Copy this file to `docs/modules/<name>.md` for every optional software module
(SPI display, motion detector, motor driver …). Keep it under 100 lines.

**Purpose:** one or two sentences: what the module does for the device.

**Status:** planned | in progress | done — **Used by:** FW | BL | both

## Hardware

| Kconfig symbol | Meaning | Default on `d1mini32` |
|---|---|---|
| `CANDIDATE_<MOD>_ENABLE` | builds the module | n |
| `CANDIDATE_<MOD>_PIN_<X>` | … | … |

- Bus / peripheral used (SPI host, I2C port, timer, PWM channel) and whether
  it can be shared with other modules.
- External parts and wiring.
- Pins follow the board-profile rule in [hardware.md](../hardware.md).

## Object dictionary

| Index | Name | Type | Access | PDO | Note |
|---|---|---|---|---|---|
| 0x…:… | | | | | |

Standard profile objects first (CiA 401 / 402 …), manufacturer objects from
0x2200 upward. Each module takes its own index range; record it here and in
[object-dictionary.md](../object-dictionary.md).

## Persistence

| Namespace / key | Type | Default | Written when |
|---|---|---|---|
| `mod_<name>` / … | | | |

## Behaviour

- Start-up state and what happens on NMT stop, reset communication, bus-off.
- Timing: task, period, anything that must not block.
- Errors: which emergency codes the module raises.

## Files

| Path | Content |
|---|---|
| `components/mod_<name>/` | `CMakeLists.txt`, `Kconfig`, sources |
| `firmware/od/` | OD additions (regenerate `OD.c` / `OD.h`) |
| `bench/tests/<nn>_<name>.yaml` | system test |

## Steps

1. …

## Acceptance

- [ ] The FW builds with the module disabled and enabled.
- [ ] System test green in the Bench report.
