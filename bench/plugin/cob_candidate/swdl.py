"""The SWDL page's download for CANdidate nodes: ``download.update`` through the bench's bus."""
from __future__ import annotations

import asyncio
import string
import threading
import time
from collections.abc import Callable

from canopen_bench.plugin import SwdlStrategy

from .download import Aborted, NoAnswer, Stopped, UpdateFailed, update
from .image import FW_PROJECT, read_image

#: what the page's bar shows while the steps after the transfer run
_PHASE_PROGRESS = {"verifying": 96, "starting": 98}


class BenchLink:
    """One node on the bench's bus, as a ``download.Link``.

    The bench answers in text and says a failure as an abort text. Numbers come as hex; on a
    real bus every value comes as the hex of its bytes read little-endian, on the demo bus a
    string comes as itself. Both are turned back into what the update expects."""

    def __init__(self, bus, node: int):
        self.bus, self.node = bus, node

    @staticmethod
    def _value(res) -> str:
        if res.ok:
            return str(res.value)
        abort = str(res.abort or "")
        if abort == "cancelled":
            raise Stopped()
        head, _, text = abort.partition(" ")
        try:
            code = int(head, 16)
        except ValueError:
            raise NoAnswer(abort) from None  # "connection lost", "not supported"
        if code == 0x05040000:               # the bench's own word for a timeout
            raise NoAnswer(abort)
        raise Aborted(code, text)

    @staticmethod
    def _at(index: int, sub: int) -> tuple[str, str]:
        return f"0x{index:04X}", f"{sub:02X}"

    def read_int(self, index: int, sub: int) -> int:
        value = self._value(self.bus.sdo_read(self.node, *self._at(index, sub)))
        return int(value, 16) if value.lower().startswith("0x") else int(value, 0)

    def read_text(self, index: int, sub: int) -> str:
        value = self._value(self.bus.sdo_read(self.node, *self._at(index, sub)))
        digits = value[2:] if value.lower().startswith("0x") else ""
        if digits and len(digits) % 2 == 0 and all(c in string.hexdigits for c in digits):
            raw = int(digits, 16).to_bytes(len(digits) // 2, "little")
            return raw.split(b"\0", 1)[0].decode("ascii", "replace")
        return value

    def write_u8(self, index: int, sub: int, value: int) -> None:
        self._value(self.bus.sdo_write(self.node, *self._at(index, sub), f"0x{value:02X}"))

    def download(self, index: int, sub: int, data: bytes,
                 progress: Callable[[int, int], bool], timeout: float) -> None:
        self._value(self.bus.sdo_download(self.node, *self._at(index, sub), data,
                                          progress=progress, timeout=timeout))

    def sleep(self, seconds: float) -> None:
        time.sleep(seconds)


class CandidateSwdl(SwdlStrategy):
    """The selected firmware file to every selected node, one after another.

    Each node runs the whole sequence of ``download.update`` in a worker thread, so the tick
    loop keeps the trace, the heartbeat watch and this page going. A node that fails gets its
    reason in ``swdl_err`` and the next one is still tried; Stop is passed to the transfer, and
    whatever has not started yet is left alone."""

    name = "candidate"
    preferred_mode = "sdo"

    def __init__(self):
        self._stop = threading.Event()

    def start(self, bench) -> None:
        path = bench.fw_path()
        if path is None:
            bench.log("SWDL no firmware file selected", "emcy0")
            return
        if bench.swdl_mode != "sdo":
            bench.log("SWDL CANdidate takes its firmware node by node over SDO — "
                      "switch the transfer to SDO", "emcy0")
            return
        data = path.read_bytes()
        info = read_image(data)
        if info is None or info.project != FW_PROJECT:
            bench.log(f"SWDL {path.name} is no CANdidate firmware image", "emcy0")
            return
        nodes = [d["node"] for d in bench.sel_devices]
        self._stop.clear()
        # every node's key before the thread writes to it: a dict that only changes values
        # can be read by the snapshot while the worker writes
        bench.swdl_prog = {n: 0 for n in nodes}
        bench.swdl_phase = {n: "waiting" for n in nodes}
        bench.swdl_err = {}
        bench.swdl_run, bench.swdl_done = True, False
        bench.log(f"SWDL {path.name} v{info.version} → "
                  + ", ".join(f"node {n:02d}" for n in nodes) + " (CiA 302-3 over SDO)")
        bench.spawn(self._run(bench, nodes, data))

    def step(self, bench) -> None:
        """Nothing to drive: the transfer runs in its thread and writes its progress itself."""

    def stop(self, bench) -> None:
        self._stop.set()

    async def _run(self, bench, nodes: list[int], data: bytes) -> None:
        try:
            for node in nodes:
                if self._stop.is_set():
                    bench.swdl_err[node] = "not started — stopped by the operator"
                    continue
                await self._one(bench, node, data)
        finally:
            bench.swdl_run, bench.swdl_done = False, True

    async def _one(self, bench, node: int, data: bytes) -> None:
        def phase(text: str) -> None:
            bench.swdl_phase[node] = text
            if text in _PHASE_PROGRESS:
                bench.swdl_prog[node] = _PHASE_PROGRESS[text]

        def progress(sent: int, total: int) -> bool:
            bench.swdl_prog[node] = round(95 * sent / total, 1)
            return not self._stop.is_set()

        try:
            outcome = await asyncio.to_thread(update, BenchLink(bench.bus, node), data,
                                              phase=phase, progress=progress,
                                              stop=self._stop.is_set)
        except Stopped:
            bench.swdl_phase[node] = "stopped"
            bench.swdl_err[node] = "stopped by the operator — the node stays in its bootloader"
            bench.log(f"SWDL node {node:02d} stopped by the operator", "emcy0")
            return
        except UpdateFailed as exc:
            bench.swdl_phase[node] = "failed"
            bench.swdl_err[node] = str(exc)
            bench.log(f"SWDL node {node:02d} {exc}", "emcy0")
            return
        except Exception as exc:  # noqa: BLE001 — a run must end, whatever broke
            bench.swdl_phase[node] = "failed"
            bench.swdl_err[node] = f"{type(exc).__name__}: {exc}"
            bench.log(f"SWDL node {node:02d} failed — {type(exc).__name__}: {exc}", "emcy0")
            return
        bench.swdl_prog[node] = 100
        bench.swdl_phase[node] = "done"
        bench.log(f"SWDL node {node:02d} runs {outcome.version} now (0x1F56 CRC-32 0x{outcome.crc:08X})")
