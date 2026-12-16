"""The plugin's entry point: what the bench reads from the package once at its start."""
from __future__ import annotations

from pathlib import Path

from canopen_bench.plugin import BenchPlugin, DemoHook, StepType, SwdlStrategy
from canopen_bench.values import Field

from .image import FW_PROJECT, MAX_SIZE, read_image

HERE = Path(__file__).resolve().parent

#: The FW's setups (setups/<name>.defaults): builds with modules, each with its own EDS
#: (eds/candidate_fw_<setup>.eds, written by tools/od_export.py) and its module mask in
#: 0x2000:05 (docs/modules/README.md). Same identity as the reference build.
SETUPS = {"tft": 0x00000004}


class CandidatePlugin(BenchPlugin):
    name = "candidate"

    def seed_eds(self) -> list[dict]:
        # Two identities: the bootloader answers under a product code of its own, and the
        # bench reads the identity again after every boot-up. A setup answers with the FW's
        # identity, so its row has a "when": the bench reads the module mask and takes the
        # setup's row where the mask is exactly the setup's, the reference build's row
        # otherwise (and where 0x2000:05 does not answer: a FW before 1.1.0).
        return [
            {"file": "candidate_fw.eds", "dev": "CANdidate FW", "ident": "0x0·0x43440001",
             "code": "CFW", "enabled": True},
            {"file": "candidate_bl.eds", "dev": "CANdidate BL", "ident": "0x0·0x43440002",
             "code": "CBL", "enabled": True},
            *({"file": f"candidate_fw_{setup}.eds", "dev": f"CANdidate FW {setup}",
               "ident": "0x0·0x43440001", "code": f"C{setup[:2].upper()}", "enabled": True,
               "when": {"index": "0x2000", "sub": "05", "value": f"0x{mask:08X}"}}
              for setup, mask in SETUPS.items()),
        ]

    def eds_dirs(self) -> list[Path]:
        return [HERE / "eds"]

    def object_panels(self) -> list[Path]:
        return sorted((HERE / "panels").glob("*.panel.yaml"))

    def symbol_dirs(self) -> list[Path]:
        return [HERE / "symbols"]

    def object_fields(self, symbols) -> dict[str, list[Field]]:
        # The command objects read as names (symbols/candidate.h): the panels offer "stop",
        # "start", "save", "load" in a dropdown, the display its page and status. No flows with buttons: those land in the
        # bench's addressing box, and switching the app or restoring defaults is no addressing.
        return {"0x1F51:01": [Field(table="eProgramControl")],
                "0x1010:01": [Field(table="eStoreParameters")],
                "0x1011:01": [Field(table="eRestoreParameters")],
                "0x2400:01": [Field(table="eDisplayPage")],
                "0x2400:07": [Field(table="eDisplayStatus")]}

    def testcase_dirs(self) -> list[Path]:
        return [HERE / "testcases"]

    def describe_firmware(self, path: Path) -> dict | None:
        """A CANdidate FW image: its version and what the app descriptor says about the build.
        A bootloader image is not claimed — the bootloader takes only candidate_fw over CAN."""
        try:
            if path.stat().st_size > MAX_SIZE:
                return None
            data = path.read_bytes()
        except OSError:
            return None
        info = read_image(data)
        if info is None or info.project != FW_PROJECT:
            return None
        return {"ver": info.version,
                "meta": f"CANdidate FW · {info.size // 1024} kB · built {info.built} · "
                        f"IDF {info.idf} · CRC-32 0x{info.crc32:08X}"}

    def swdl_strategy(self) -> SwdlStrategy | None:
        from .swdl import CandidateSwdl
        return CandidateSwdl()

    def demo_hooks(self) -> list[DemoHook]:
        from .demo import CandidateDemo
        return [CandidateDemo()]

    def step_types(self) -> list[StepType]:
        from .steps import DownloadStep, WaitAppStep
        return [DownloadStep(), WaitAppStep()]

    def emcy_codes(self) -> dict[int, str]:
        # Sent by the bootloader whenever it runs in place of the chosen FW (the extra bytes
        # carry 0x1F57, then 0x02), and by a FW that runs again after the IDF bootloader
        # rolled back the new one (the extra bytes carry that image's CRC; cleared at once).
        return {0x6200: "an image did not run: the FW failed the check at boot or did not "
                        "confirm itself, and the previous FW runs again or, without one, the "
                        "bootloader"}

    def mcp_instructions(self) -> str:
        return ("CANdidate is an ESP32 CANopen reference node with two apps under one node-ID: "
                "the FW (product code 0x43440001) and its bootloader (0x43440002). The firmware "
                "download follows CiA 302-3 (0x1F50 data, 0x1F51 control, 0x1F56 CRC-32, "
                "0x1F57 flash status); the swdl tool runs it, from the FW or the bootloader. "
                "0x2100 injects faults: :01 an EMCY code, :02 a heartbeat pause, :03 an SDO "
                "delay, :04 = 1 a bus-off.")
