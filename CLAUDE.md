# CANdidate

ESP32 CANopen reference node (bootloader app + firmware app) for CANopen
Bench. Plan and decisions: `docs/README.md` is the index. Read only the files
a task needs; `docs/architecture.md` first.

## Repo map (target; most of it does not exist before its milestone)

- `components/CANopenNode/` — submodule of the fork, never edited locally
- `components/co_port_esp32/` — CANopenNode driver on `esp_twai`, tasks, LSS
- `components/candidate_common/` — board profile, persistence (NVS), versions
- `components/mod_<name>/` — optional modules (sensor, display, WiFi …), FW only (from M7)
- `components/bus_<name>/` — shared buses of the modules (I2C from M7, SPI from M8), FW only
- `bootloader_app/` — BL app (`factory`): `main/`, `od/`, `config/` (stack switches)
- `firmware/` — FW app (`ota_0` / `ota_1`): `main/`, `od/`, `config/` (stack switches)
- `boards/` — one `<name>.defaults` per board
- `setups/` — one `<name>.defaults` per setup: the modules a build contains; `<name>/od/` its generated OD (from M7)
- `partitions.csv` — shared flash layout
- `tools/` — `flash_all.py`, `update.py`, `nanobot-skills/`
- `tests/` — host tests (pytest), see `docs/testing.md`
- `bench/plugin/` — CANopen Bench plugin (wheel `cob-candidate`): EDS, panels
  with named command values, system tests, the shared download sequence. Written by the Bench
  session (M5); here only `eds/` changes, through `od_export.py`
- `docs/` — architecture, hardware, OD, testing, `milestones/`, `modules/`
- `data/` — board pictures (pinout, top/bottom view), one folder per board

## Commands (ESP-IDF v6.1.1; app builds valid from M1)

Activate the IDF environment first in every new shell (Windows, EIM install):
`. C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1 | Out-Null`

Run `idf.py` inside the app folder (`firmware/`, later `bootloader_app/`):

```
idf.py -D BOARD=d1mini32 build
idf.py -p <port> flash
# self test without transceiver (own build folder and sdkconfig):
idf.py -B build_selftest -D SDKCONFIG=build_selftest/sdkconfig -D CANDIDATE_SELFTEST=1 build
idf.py -B build_selftest -D SDKCONFIG=build_selftest/sdkconfig -p <port> flash
# FW of a setup (firmware/ only; own build folder and sdkconfig, enforced):
idf.py -B build_<setup> -D SDKCONFIG=build_<setup>/sdkconfig -D BOARD=d1mini32 -D SETUP=<setup> build
python ../tools/serial_log.py <port> 30   # reset the board, print its log (no TTY needed)
python ../tools/od_export.py firmware     # after editing firmware/od/*.xdd or a module fragment: reference + every setup
python tools/flash_all.py --port <p> [--selftest | --setup <name>] [--boot fw|bl] [--erase] [--no-build] [--fctry <file>]   # build + flash both apps
python tools/make_fctry.py --hw-variant <n> --serial <n>   # factory data image build/fctry.bin
python tools/update.py --interface ixxat --channel 0 --node 0x10 <image.bin>   # needs the adapter: disconnect the Bench first
python -m pytest tests bench/plugin/tests   # host tests: plain Python, no IDF environment, no board
```

## Conventions

- Code, comments and docs are English. Chat with the owner is German.
- No GPIO number outside `boards/`. Node-ID and bitrate only from persistence.
- `OD.c` / `OD.h` and EDS files are generated from the `.xdd` with
  `tools/od_export.py` (CANopenEditor CLI). Never edit them by hand.
- One place per fact (see `docs/README.md`). A change in behaviour updates the
  doc in the same commit. Docs stay around 100 lines per file.
- Statements marked "verify in Mx" are untested. Test them in that milestone
  and remove the mark or correct the statement.
- Versions: `firmware/version.txt` and `bootloader_app/version.txt` are the
  only source; raise them with the change (`docs/versioning.md`). Tags and
  `CHANGELOG.md` sections only when the owner asks.
- A new optional feature (display, sensor, motor) is a module: own component,
  own Kconfig, own file from `docs/modules/_template.md`.
- Commit and push only when the owner asks.

## Model routing

Work is split by role. The main thread (Fable, effort `high`, see
`.claude/settings.json`) keeps: understanding the request, architecture,
ambiguous decisions, planning, review.

| Role | Does | Runs as |
|---|---|---|
| scout | read-only lookups, check runs that only report | nanobot skill `$cd-scout`, fast session |
| implementer | executes a fully specified plan | nanobot skill `$cd-implementer`, coder session |
| tester | writes, runs and fixes host and system tests | nanobot skill `$cd-tester`, coder session |
| planner | delegated reasoning, judgment-heavy work | Agent tool: Plan or general-purpose with `model: "opus"` |

- **Use nanobot whenever it is installed.** Which model serves the fast and
  the coder session is the machine's business (Haiku and Sonnet on the main
  development machine, possibly local models elsewhere). The nanobot path and
  the session names come from the user's global instructions.
- Call form: `nanobot agent -s <session> --no-markdown -m "$cd-<role> Project folder: <absolute path>. <task>"`.
  The task must stand alone: goal, absolute paths, what to report.
- The skills read their role text from `.claude/agents/<role>-agent.md`.
  Skill sources are in `tools/nanobot-skills/`; on a new machine copy them to
  the nanobot workspace `skills/` folder.
- **Without nanobot:** the same files work as Claude subagents (scout-agent
  on Haiku, the others on Sonnet).
- Use the roles proactively. Once a change is fully planned, hand it to the
  implementer instead of coding on the main thread.
- A report is not proof: check the diff or rerun the decisive command.
- Questions about CANopen Bench internals that its code does not answer go to
  the Bench sessions, not to guesswork.

### Keep Fable on the main thread

- Built-in agents inherit the main model, so never call one without a model:
  Explore → scout; Plan → `model: "opus"`; general-purpose → the coder role,
  or `"opus"` for judgment-heavy work. Workflow `agent()` calls always set
  `opts.model`.
- No `model: "fable"` on any Agent or Workflow call.
- The advisor is Fable. Consult it only when the owner asks or an approach
  has failed twice; each call re-reads the whole session.
- After a run with several agents, report their token counts per model where
  the result carries them.
