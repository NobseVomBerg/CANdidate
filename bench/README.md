# CANdidate on CANopen Bench

`plugin/` is the bench plugin `cob-candidate`: an open example of a vendor plugin. It brings
the two EDS files, object panels with named command values, the system tests and the firmware download
(CiA 302-3), plus a simulation of both apps for the bench's demo mode. It needs
`canopen-bench` 1.0.206 or later (the bench reads a device's identity again after its
boot-up, so the EDS follows the switch between FW and BL; a boot-up answers one
`wait_for`, so a case that switches twice waits for the second boot-up; and the object
list of the bootloader, whose EDS has a domain object without a default, can be shown).

## Set up a bench

1. Install the plugin into the Python that runs the bench:
   `pip install -e bench/plugin` (development), or build a wheel with
   `python -m pip wheel bench/plugin --no-deps -w dist` and upload it under
   Setup › Extensions. Restart the bench.
2. Setup › Firmware folder: `firmware/build` of this repository, so the bench finds
   `candidate_fw.bin` (the system tests name that file). Release assets work too.
3. Adapter and bitrate (500 kbit/s by default), connect, scan. The node answers on node-ID
   0x10 as `CANdidate FW` (product code 0x43440001) or `CANdidate BL` (0x43440002); the
   EDS is assigned by that identity.

## What the plugin contributes

| Part | Where | What |
|---|---|---|
| EDS rows | `plugin.py` `seed_eds` | FW and BL, one identity each; a row per FW setup (`SETUPS`: tft) with the FW's identity and a `when` on the module mask 0x2000:05, chosen where the mask is exactly the setup's |
| EDS files | `cob_candidate/eds/` | generated from the `.xdd` files by `tools/od_export.py`; not edited by hand |
| Object panels | `cob_candidate/panels/` | LED, device info with the module mask, program, store / restore, fault injection; a display box where bit 2 of the module mask is set (page, the four lines as text, brightness; status read only). One FW panel for every setup (`candidate_fw*.eds`). BL: flash status |
| Named values | `cob_candidate/symbols/candidate.h`, `plugin.py` `object_fields` | program control stop / start / reset / clear, store "save", restore "load", display page and status: the panels offer them in a dropdown. No flows: the bench lists flow buttons in its addressing box |
| System tests | `cob_candidate/testcases/` | TC9101–TC9164 and, for the display module, TC9401–TC9407; see below |
| Firmware list | `describe_firmware` | claims `candidate_fw` images up to 1.5 MB (one FW slot); BL images are not claimed |
| Download | `swdl.py` | the sequence of `download.py` through the bench's bus |
| Test steps | `steps.py` | `candidate.download`: change the image, stop halfway, expect an abort. `candidate.wait_app`: wait until 0x1018:02 answers the FW or the BL, through a restart |
| Demo | `demo.py` | both apps, the switch, the download and its checks on the demo bus |

## Firmware download

`download.py` holds the sequence (docs/milestones/M4-program-download.md): FW to bootloader,
domain download to 0x1F50:01 with the size announced, 0x1F57 = 0 and 0x1F56 = CRC-32 of the
file, start, FW answers again with that CRC in 0x1F56. A FW answering with another CRC is the
previous one: the new FW failed the check at boot or did not confirm itself and was rolled
back. It talks to the node only through a small `Link` (read a
number, read a text, write one byte, download, sleep) and imports neither the bench nor
python-canopen, so `tools/update.py` can run the same sequence through python-canopen.

The bench sends the image segmented, never as a block transfer. In the self test that took
41.1 s for 270 kB (block: 12.6 s). On a real bus it is slower: with an IXXAT USB-to-CAN V2 at
500 kbit/s the whole SWDL step of TC9101 (to the bootloader, 257 kB segmented, image check,
start) took 63.6 s. Stop on the SWDL page ends the transfer; the node waits in its bootloader with 0x1F57 =
0x02. The image went into the other FW slot, so the FW installed before still starts with
0x1F51 = 1.

## System tests

The download cases:

| Id | Test | Needs |
|---|---|---|
| 9101 | update from the FW | |
| 9102 | the same version twice | |
| 9103 | image of another project: abort 0x08000020, 0x1F57 = 0x06, the old FW still starts | |
| 9104 | image cut short: abort 0x08000020 at the end, the old FW still starts, then a good update | an image > 100000 bytes |
| 9105 | download stopped halfway: 0x1F57 = 0x02, then a good update | a real bus (ERROR on the demo bus) |
| 9106 | update started in the bootloader | |
| 9107 | download stopped halfway: the old FW still starts, 0x1F56 keeps its CRC | a real bus (ERROR on the demo bus) |

All of them leave the node in its FW with a valid program. The cases for the other functions,
TC9110 to TC9164, and where each one runs (demo bus, real bus, with an operator) are listed in
[docs/testing.md](../docs/testing.md).

The display cases (docs/modules/display.md). Each starts with a precondition on bit 2 of the
module mask 0x2000:05 and is skipped where it is missing: on a build without the module and in
the bootloader.

| Id | Test | Needs |
|---|---|---|
| 9401 | 0x2400 has seven sub-indexes, status 0 (the panel answered), the status is read-only | |
| 9402 | page 1 and 0; 2: abort 0x06090031, the page stays | |
| 9403 | the four lines as text: short, 20 characters, a shorter one over a longer one, filled up to 20 bytes; 21 characters: abort 0x06070012, the line stays | |
| 9404 | brightness 10, 0, 100; 101: abort 0x06090031, the value stays | |
| 9405 | page, a line and the brightness across save and a reset; load and a reset bring the defaults | a real bus, node-ID 0x10, 500 kbit/s |
| 9406 | by eye: the status page and its colours, the EMCY row red with an injected code, the text page | an operator |
| 9407 | by eye: the backlight at 10 % for three seconds | an operator; Lite on the backlight pin |

They write the lines with `sdo_write` and `text` (canopen-bench 1.0.214), and leave the status
page, empty lines and 100 % brightness.

## Demo mode

The demo bus makes a device from each enabled EDS row: two from the BL row (in their
bootloader without a FW, like a board after `flash_all.py --boot bl`) and one from the FW row.
The hook answers identity, versions, program control and status by state and checks a
downloaded image the way the bootloader does (header, length, checksum, SHA-256). Not
simulated: timing, stopping a transfer halfway, the rollback of an unconfirmed FW.

The simulated FW answers the module mask of the build its EDS belongs to, and on a device made
from a setup's EDS the display refuses what the FW refuses: a page above 1, a brightness above
100, a line of more than 20 bytes. The demo bus makes no such device by itself (a setup's row
is chosen by the mask and is no demo device); the plugin's tests make one, so TC9401 to TC9404
run there. On the three demo devices the display cases are skipped.

## Tests

`python -m pytest bench/plugin/tests` runs the unit tests of `image.py` and `download.py` with
plain Python. The bench tests run where `canopen_bench` can be imported: on the demo bus, and
on a real `CanopenBus` against `tests/fake_node.py` on python-can's virtual bus — the bench's
segmented download against the simulated bootloader, frame by frame. `pip install -e
bench/plugin` brings the bench they need from PyPI.
