"""CANdidate on the bench's demo bus: the two apps, the switch between them and the program
download, so the SWDL page, the flows and the system tests run without a board.

A demo device made from the FW's EDS row starts in its FW with a valid program; one made from
the BL's row starts in its bootloader without one, like a board fresh from flash_all.py
without the FW. The objects of the other app are not served: a FW object read in the
bootloader is refused, as on the board. What the hook does not answer, the demo bus answers
from the EDS the device was made from.

The node has two FW slots, as on the board: a download goes into the slot that does not hold
the installed FW, so a download that fails after the header leaves that FW, which still starts.

A device made from a setup's EDS (candidate_fw_<setup>.eds) is that build: its module mask is
the setup's, and the display refuses what the FW refuses (a page above 1, a brightness above
100, a line of more than 20 bytes). The demo bus makes no such device by itself, because a
setup's row is chosen by the mask; the tests make one.

Not simulated: the time things take, a client abort halfway through (the demo bus hands the
image over in one piece) and a FW that does not confirm itself, so no rollback either.
"""
from __future__ import annotations

import zlib
from dataclasses import dataclass

from canopen_bench.bus.interface import SdoResult
from canopen_bench.plugin import DemoHook

from .download import CLEAR, PRODUCT_BL, PRODUCT_FW, RESET, START, STOP
from .image import FW_PROJECT, MAX_SIZE, read_image, version_code, whole_image_fault

#: what the simulated apps call themselves
FW_VERSION = "1.2.2"
BL_VERSION = "1.0.1"

#: objects only the bootloader has (docs/object-dictionary.md). The FW has everything past
#: device info besides — fault injection, the LED, the modules of a setup — and the module
#: mask 0x2000:05; the bootloader has 0x2000:01 to :04 and nothing above. The FW sets the
#: mask from its build, and a setup's EDS is that build: the mask is answered by the file
#: the device was made from.
_BL_ONLY = {0x1F50, 0x1F57}
_FW_FROM = 0x2100

#: the display module (docs/modules/display.md): 0x2400, what its sub-indexes take at most
_DISPLAY = 0x2400
_DISPLAY_MAX = {1: 1, 6: 100}        # page, brightness
_DISPLAY_LINES = range(2, 6)
_LINE_LEN = 20

_NO_OBJECT = "0x06020000 object does not exist"
_NO_SUB = "0x06090011 sub-index does not exist"
_DEVICE_STATE = "0x08000022 data cannot be transferred or stored because of the device state"
_BAD_IMAGE = "0x08000020 data cannot be transferred or stored"
_FLASH_FAILED = "0x06060000 access failed due to a hardware error"
_INVALID = "0x06090030 value range of parameter exceeded"
_TOO_HIGH = "0x06090031 value of parameter written too high"
_TOO_LONG = "0x06070012 data type does not match, length of service parameter too high"


@dataclass
class _Node:
    file: str          # the EDS row the demo device was made from
    app: str           # "fw" or "bl"
    fw_valid: bool
    fw_version: str
    fw_crc: int
    status: int        # 0x1F57:01
    led: int = 0       # 0x6200:01


def _ok(value: str) -> SdoResult:
    return SdoResult(ok=True, value=value)


def _no(abort: str) -> SdoResult:
    return SdoResult(ok=False, abort=abort)


def module_mask(file: str) -> int:
    """The module mask of the build an EDS file belongs to: a setup's for
    candidate_fw_<setup>.eds, 0 for the reference build."""
    from .plugin import SETUPS
    return SETUPS.get(file.removeprefix("candidate_fw_").removesuffix(".eds"), 0)


def _ident(text: str) -> tuple[int, int] | None:
    vendor, _, product = str(text).partition("·")
    try:
        return int(vendor, 16), int(product, 16)
    except ValueError:
        return None


class CandidateDemo(DemoHook):
    name = "candidate"

    def __init__(self):
        self._nodes: dict[int, _Node] = {}

    def _node(self, bus, node: int) -> _Node | None:
        """The simulated CANdidate at ``node``, or None where the demo device is another
        family's. Made on first use, and anew when a scan made another device of the node."""
        profile = bus.profile(node)
        ident = _ident(profile["ident"]) if profile else None
        if ident not in ((0, PRODUCT_FW), (0, PRODUCT_BL)):
            self._nodes.pop(node, None)
            return None
        known = self._nodes.get(node)
        if known is None or known.file != profile["file"]:
            fresh_fw = ident == (0, PRODUCT_FW)
            known = self._nodes[node] = _Node(
                file=profile["file"], app="fw" if fresh_fw else "bl", fw_valid=fresh_fw,
                fw_version=FW_VERSION if fresh_fw else "", fw_crc=0,
                status=0x00 if fresh_fw else 0x02)
        return known

    @staticmethod
    def _restart(bus, node: int) -> None:
        bus.set_nmt(node, "Pre-Operational")
        bus.queue_raw(0x700 + node, b"\x00")

    @staticmethod
    def _refused(n: _Node, index: int, sub: int) -> SdoResult | None:
        """The abort for an object the running app does not have, or None."""
        if n.app == "bl" and (index, sub) == (0x2000, 5):
            return _no(_NO_SUB)
        if (n.app == "bl" and index >= _FW_FROM) or (n.app == "fw" and index in _BL_ONLY):
            return _no(_NO_OBJECT)
        return None

    def on_sdo_read(self, bus, node, index, sub):
        n = self._node(bus, node)
        if n is None:
            return None
        idx, s = int(index, 16), int(sub or "0", 16)
        if (refused := self._refused(n, idx, s)) is not None:
            return refused
        fw = n.app == "fw"
        version = n.fw_version if fw else BL_VERSION
        answers = {
            (0x1018, 1): "0x00000000",
            (0x1018, 2): f"0x{PRODUCT_FW if fw else PRODUCT_BL:08X}",
            (0x1018, 3): f"0x{version_code(version):08X}",
            (0x1008, 0): "CANdidate FW" if fw else "CANdidate BL",
            # a board without factory data: hardware variant 1, set at run time
            # (the EDS defaults say 0 and an empty string)
            (0x1009, 0): "1",
            (0x2000, 1): "0x0001",
            (0x100A, 0): version,
            (0x1F51, 1): "0x01" if fw else "0x00",
            (0x1F56, 1): f"0x{n.fw_crc:08X}",
            (0x1F57, 1): f"0x{n.status:02X}",
            (0x2000, 2): f"0x{version_code(BL_VERSION):08X}",
            (0x2000, 3): f"0x{version_code(n.fw_version) if n.fw_valid else 0:08X}",
            (0x2000, 4): "0x01" if fw else "0x02",
            (0x2000, 5): f"0x{module_mask(n.file):08X}",
            (0x6200, 1): f"0x{n.led:02X}",
        }
        value = answers.get((idx, s))
        return _ok(value) if value is not None else None

    def on_sdo_write(self, bus, node, index, sub, value):
        n = self._node(bus, node)
        if n is None:
            return None
        idx, s = int(index, 16), int(sub or "0", 16)
        if (refused := self._refused(n, idx, s)) is not None:
            return refused
        if (idx, s) == (0x6200, 1):
            n.led = int(value, 16) & 0x01
            return _ok(value)
        if idx == _DISPLAY:
            # what the FW checks; a value that passes is stored by the demo bus
            if s in _DISPLAY_MAX and int(value, 16) > _DISPLAY_MAX[s]:
                return _no(_TOO_HIGH)
            if s in _DISPLAY_LINES and len(value.removeprefix("0x")) > 2 * _LINE_LEN:
                return _no(_TOO_LONG)
            return None
        if (idx, s) != (0x1F51, 1):
            return None
        command = int(value, 16)
        if command not in (STOP, START, RESET, CLEAR):
            return _no(_INVALID)
        if n.app == "fw":
            if command == CLEAR:
                return _no(_DEVICE_STATE)  # the bootloader's to do (app_update.c)
            if command == STOP:
                n.app = "bl"
            if command != START:
                self._restart(bus, node)
            return _ok(value)
        if command == START:
            if not n.fw_valid:
                return _no(_DEVICE_STATE)
            n.app = "fw"
        elif command == CLEAR:
            n.fw_valid, n.fw_version, n.fw_crc, n.status = False, "", 0, 0x02
        if command in (START, RESET):
            self._restart(bus, node)
        return _ok(value)

    def on_sdo_download(self, bus, node, index, sub, data):
        n = self._node(bus, node)
        if n is None:
            return None
        idx, s = int(index, 16), int(sub or "0", 16)
        if (refused := self._refused(n, idx, s)) is not None:
            return refused
        if (idx, s) != (0x1F50, 1):
            return None
        info = read_image(data)
        if info is None or info.project != FW_PROJECT:
            n.status = 0x06       # refused at the header
            return _no(_BAD_IMAGE)
        # the header passed: the image goes into the other slot, and whatever fails from here on
        # leaves the installed FW valid, as on the board
        if len(data) > MAX_SIZE:
            n.status = 0x0A
            return _no(_FLASH_FAILED)
        if whole_image_fault(data) is not None:
            n.status = 0x06
            return _no(_BAD_IMAGE)
        n.fw_valid, n.fw_version, n.fw_crc, n.status = True, info.version, zlib.crc32(data), 0x00
        return _ok(str(len(data)))
