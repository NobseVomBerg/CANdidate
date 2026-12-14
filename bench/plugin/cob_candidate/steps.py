"""The plugin's test steps: ``candidate.download`` and ``candidate.wait_app``.

``candidate.download``: one program download in a test case, with what a test needs to make
it go wrong and what it then expects.

The core's ``swdl`` step is the good path: it takes a file from the firmware library and fails
when the download fails. This step takes the same file and may change it first, may stop the
transfer halfway, and passes when the node answers the way the test says::

    - candidate.download: {file: candidate_fw.bin}                       # good update
    - candidate.download: {file: candidate_fw.bin, project: candidate_xx,
                           expect_abort: "0x08000020", expect_status: "0x06"}
    - candidate.download: {file: candidate_fw.bin, cut: 100000, expect_abort: "0x08000020"}
    - candidate.download: {file: candidate_fw.bin, flip: 50000, expect_abort: "0x08000020"}
    - candidate.download: {file: candidate_fw.bin, stop_at: "50%", expect_status: "0x02"}

``cut`` keeps that many bytes, ``flip`` inverts the lowest bit of the byte at that offset,
``project`` writes another project name into the app descriptor, ``stop_at`` stops the
transfer once that many bytes (or that share) are sent. ``start: false`` ends in the
bootloader. ``expect_abort`` is the SDO abort the download must end with, ``expect_status``
the value 0x1F57:01 must answer afterwards — only the bootloader has that object, so it needs
a download that failed or ``start: false``. Without ``expect_abort`` the download must succeed,
or with ``stop_at`` be stopped.
"""
from __future__ import annotations

import asyncio
import threading
from pathlib import Path

from canopen_bench.plugin import StepType

from .download import (
    BOOTUP_TIMEOUT_S,
    PRODUCT_BL,
    PRODUCT_FW,
    Stopped,
    UpdateFailed,
    app_name,
    flash_status,
    status_text,
    update,
    wait_for,
)
from .image import with_project
from .swdl import BenchLink

_KEYS = {"file", "node", "cut", "flip", "project", "stop_at", "start",
         "expect_abort", "expect_status"}


def _number(value) -> int:
    """A number as a test case writes it: hex with 0x, otherwise decimal."""
    text = str(value).strip()
    return int(text, 16) if text.lower().startswith("0x") else int(text, 10)


def _stop_after(value, total: int) -> int:
    text = str(value).strip()
    if text.endswith("%"):
        return max(1, int(total * float(text[:-1]) / 100))
    return _number(text)


class DownloadStep(StepType):
    key = "download"

    def validate(self, val) -> str | None:
        if not isinstance(val, dict) or not val.get("file"):
            return "candidate.download: needs {file: <name in the firmware library>}"
        unknown = sorted(set(val) - _KEYS)
        if unknown:
            return f"candidate.download: unknown key(s) {', '.join(unknown)}"
        try:
            for key in ("cut", "flip", "expect_abort", "expect_status"):
                if key in val:
                    _number(val[key])
            if "stop_at" in val:
                _stop_after(val["stop_at"], 100)
        except ValueError as exc:
            return f"candidate.download: {exc}"
        return None

    def label(self, val) -> str:
        how = ", ".join(f"{k} {val[k]}" for k in ("project", "cut", "flip", "stop_at") if k in val)
        return f"download {val.get('file')}" + (f" ({how})" if how else "")

    async def execute(self, bench, bus, node, val, regs, builtins) -> tuple[str, str]:
        from canopen_bench.core import _resolve

        if "stop_at" in val and bench.demo:
            return "error", ("candidate.download: stop_at needs a bus that transfers in pieces — "
                             "the demo bus hands the image over at once")
        name = Path(str(val["file"])).name
        path = Path(bench.paths.get("fw", "")) / name
        if not path.is_file():
            return "fail", f"candidate.download: {name} is not in the firmware folder"
        data = path.read_bytes()
        if "project" in val:
            data = with_project(data, str(val["project"]))
        if "cut" in val:
            data = data[:_number(val["cut"])]
        if "flip" in val:
            at = _number(val["flip"])
            data = data[:at] + bytes([data[at] ^ 0x01]) + data[at + 1:]
        target = int(_resolve(val["node"], regs, builtins)) if "node" in val else node
        stop_at = _stop_after(val["stop_at"], len(data)) if "stop_at" in val else None
        stopped = threading.Event()

        def progress(sent: int, total: int) -> bool:
            if stop_at is not None and sent >= stop_at:
                stopped.set()
                return False
            return True

        link = BenchLink(bus, target)
        failure: UpdateFailed | None = None
        try:
            outcome = await asyncio.to_thread(update, link, data, progress=progress,
                                              start=bool(val.get("start", True)))
            said = f"node {target:02d} took {name}" + (f", runs {outcome.version}"
                                                       if outcome.version else "")
        except Stopped:
            said = f"stopped after {stop_at} bytes"
        except UpdateFailed as exc:
            failure, said = exc, str(exc)
        status = await asyncio.to_thread(flash_status, link)
        said += f"; 0x1F57 = {status_text(status)}" if status is not None else ""

        if "expect_abort" in val:
            want = _number(val["expect_abort"])
            got = failure.abort if failure is not None else None
            if got != want:
                return "fail", (f"expected abort 0x{want:08X}, got "
                                + (f"0x{got:08X}" if got is not None else "none") + f" — {said}")
        elif failure is not None:
            return "fail", said
        elif stop_at is not None and not stopped.is_set():
            return "fail", f"the transfer ended before {stop_at} bytes — {said}"
        if "expect_status" in val:
            want = _number(val["expect_status"])
            if status != want:
                return "fail", f"expected 0x1F57 = {status_text(want)} — {said}"
        return "ok", said


_APPS = {"fw": PRODUCT_FW, "bl": PRODUCT_BL}


class WaitAppStep(StepType):
    """``candidate.wait_app``: until 0x1018:02 answers the product code of one of the two apps,
    through the restart after a 0x1F51:01 command, while the node does not answer::

        - sdo_write: {index: "0x1F51", sub: "0x01", value: 1, size: 1}
        - candidate.wait_app: {app: fw}               # timeout 10 s unless given
        - candidate.wait_app: {app: bl, timeout: 5}

    The product code names the app that answers now. A boot-up frame does not tell the two apps
    apart, and a ``wait_for`` on one takes any boot-up from less than 400 ms before the step
    (the bench's look-back) that no ``wait_for`` has used yet. After ``candidate.download`` that
    can be the boot-up of the bootloader the download switched to: an image refused at its header
    ends the step a few hundred milliseconds after that boot-up, the wait returned at once, and
    the next read still met the bootloader, which was only about to start the FW."""

    key = "wait_app"

    def validate(self, val) -> str | None:
        if not isinstance(val, dict) or val.get("app") not in _APPS:
            return "candidate.wait_app: needs {app: fw} or {app: bl}"
        unknown = sorted(set(val) - {"app", "timeout", "node"})
        if unknown:
            return f"candidate.wait_app: unknown key(s) {', '.join(unknown)}"
        try:
            if float(val.get("timeout", BOOTUP_TIMEOUT_S)) <= 0:
                return "candidate.wait_app: timeout must be more than 0 s"
        except (TypeError, ValueError):
            return f"candidate.wait_app: timeout {val.get('timeout')!r} is no number of seconds"
        return None

    def label(self, val) -> str:
        product = _APPS.get(val.get("app"), 0)
        return f"wait for {app_name(product)} (0x1018:02 = 0x{product:08X})"

    async def execute(self, bench, bus, node, val, regs, builtins) -> tuple[str, str]:
        from canopen_bench.core import _resolve

        target = int(_resolve(val["node"], regs, builtins)) if "node" in val else node
        product = _APPS[val["app"]]
        timeout = float(val.get("timeout", BOOTUP_TIMEOUT_S))
        others: list[int] = []   # every other product code that answered meanwhile

        def other(answered: int) -> None:
            others.append(answered)

        try:
            await asyncio.to_thread(wait_for, BenchLink(bus, target), product, timeout,
                                    give_up=other)
        except UpdateFailed as exc:
            said = exc.reason
            if others:
                said += f"; 0x1018:02 answered {app_name(others[-1])}"
            return "fail", said
        except Stopped:
            return "error", "stopped"
        return "ok", f"node {target:02d}: {app_name(product)} answers"
