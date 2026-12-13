"""The CiA 302-3 update of a CANdidate node, apart from how the bytes reach the bus.

One sequence for every caller: ``tools/update.py`` runs it through python-canopen, the
CANopen Bench plugin through the bench's own bus. A caller supplies a ``Link`` to one node and
gets the steps, the checks and the error texts (docs/milestones/M4-program-download.md):

1. 0x1018:02 says which app runs. A running FW is sent to its bootloader (0x1F51:01 = 0),
   and the bootloader is waited for until 0x1018:02 answers its product code.
2. The image goes to 0x1F50:01 as one domain download with its size announced.
3. 0x1F57:01 must be 0 (valid program) and 0x1F56:01 the CRC-32 of the file.
4. 0x1F51:01 = 1 starts the FW; 0x1018:02 answers the FW's product code again, 0x1F56:01
   the CRC-32 of the file, and 0x100A is the version that runs now. A new FW that fails the
   check at boot or does not confirm itself is rolled back: the previous FW, in the other
   slot, answers in its place with the CRC of its own image.

Nothing here imports the bench or python-canopen.
"""
from __future__ import annotations

import time
import zlib
from collections.abc import Callable
from dataclasses import dataclass
from typing import Protocol

VENDOR = 0x00000000
PRODUCT_FW = 0x43440001
PRODUCT_BL = 0x43440002

#: 0x1F51:01 program control
STOP, START, RESET, CLEAR = 0, 1, 2, 3

#: 0x1F57:01 flash status: error code << 1 | busy bit, as in Zephyr's canopen_program.c
FLASH_STATUS = {0x00: "valid program", 0x01: "busy", 0x02: "no valid program",
                0x06: "image format or CRC error", 0x0A: "flash write error"}

#: the bootloader is up about 0.4 s after the FW took 0x1F51:01 = 0
BOOTUP_TIMEOUT_S = 10.0
#: After the start. A new FW that never gets its CANopen stack going restarts unconfirmed after
#: 10 s (CONFIRM_TIMEOUT_MS in firmware/main/main.c), and the previous FW answers about a second
#: later. Waited for that long, a rollback is told as one, not as a FW that never answered.
START_TIMEOUT_S = 15.0
#: The answer to the last piece waits until the bootloader has checked the whole image:
#: 112 ms for 270 kB in the self test, growing with the image. update.py has always waited 10 s.
END_TIMEOUT_S = 10.0
POLL_S = 0.2


class Aborted(Exception):
    """The node answered with an SDO abort."""

    def __init__(self, code: int, text: str = ""):
        super().__init__(f"0x{code:08X}" + (f" {text}" if text else ""))
        self.code = code


class NoAnswer(Exception):
    """The node did not answer in time, or the connection is gone."""


class Stopped(Exception):
    """The caller asked to stop."""


class Link(Protocol):
    """One node, the way the update needs it. Every method raises ``Aborted``, ``NoAnswer``
    or ``Stopped`` instead of returning a failure."""

    def read_int(self, index: int, sub: int) -> int: ...

    def read_text(self, index: int, sub: int) -> str: ...

    def write_u8(self, index: int, sub: int, value: int) -> None: ...

    def download(self, index: int, sub: int, data: bytes,
                 progress: Callable[[int, int], bool], timeout: float) -> None:
        """All of ``data`` to one object, its size announced first. ``progress(sent, total)``
        after every piece; False stops the transfer with ``Stopped``. ``timeout`` is how long
        the answer to the last piece may take."""
        ...

    def sleep(self, seconds: float) -> None: ...


class UpdateFailed(Exception):
    """A step did not do what it must. ``step`` names it; ``abort`` is the SDO abort code
    where the node answered one."""

    def __init__(self, step: str, reason: str, abort: int | None = None):
        super().__init__(f"{step}: {reason}")
        self.step, self.reason, self.abort = step, reason, abort


@dataclass(frozen=True)
class Outcome:
    crc: int          # 0x1F56:01 after the download
    version: str = ""  # 0x100A of the started FW; "" when it was not started


def app_name(product: int) -> str:
    return {PRODUCT_FW: "the FW", PRODUCT_BL: "the bootloader"}.get(product, f"0x{product:08X}")


def status_text(status: int) -> str:
    return f"0x{status:02X} {FLASH_STATUS.get(status, 'unknown')}"


def running(link: Link) -> int:
    """0x1018:02: the product code of the app that answers."""
    return link.read_int(0x1018, 2)


def wait_for(link: Link, product: int, timeout: float = BOOTUP_TIMEOUT_S,
             stop: Callable[[], bool] = lambda: False,
             give_up: Callable[[int], str | None] = lambda answered: None) -> None:
    """Until 0x1018:02 answers ``product``.

    The product code is polled rather than a boot-up frame awaited: polling works through any
    link, and it tells the two apps apart, which a boot-up does not. ``give_up`` hears every
    other product code that answers; a reason from it ends the wait with ``UpdateFailed``
    instead of at the timeout."""
    deadline = time.monotonic() + timeout
    while True:
        try:
            answered = running(link)
            if answered == product:
                return
            reason = give_up(answered)
            if reason:
                raise UpdateFailed("boot-up", reason)
        except (NoAnswer, Aborted):
            pass  # restarting
        if stop():
            raise Stopped()
        if time.monotonic() >= deadline:
            raise UpdateFailed("boot-up", f"{app_name(product)} did not answer within {timeout:g} s")
        link.sleep(POLL_S)


def to_bootloader(link: Link, *, phase: Callable[[str], None] = lambda text: None,
                  stop: Callable[[], bool] = lambda: False,
                  timeout: float = BOOTUP_TIMEOUT_S) -> None:
    """A running FW goes to its bootloader; a bootloader stays. Any other device is refused."""
    try:
        product = running(link)
    except (NoAnswer, Aborted) as exc:
        raise UpdateFailed("identity", f"0x1018:02 not read ({str(exc) or 'no answer'})") from exc
    if product == PRODUCT_FW:
        phase("to bootloader")
        try:
            link.write_u8(0x1F51, 1, STOP)
        except (NoAnswer, Aborted) as exc:
            raise UpdateFailed("stop", f"0x1F51:01 = 0 not taken ({str(exc) or 'no answer'})",
                               getattr(exc, "code", None)) from exc
        wait_for(link, PRODUCT_BL, timeout, stop)
    elif product != PRODUCT_BL:
        raise UpdateFailed("identity", f"0x1018:02 = 0x{product:08X}, no CANdidate")


def _back_in_bl(link: Link, answered: int) -> str | None:
    """While the FW is waited for after the start: the bootloader answering with no valid
    program means the FW will not come. Until it restarts, the bootloader still answers with the
    valid program it was told to start; once it runs again in place of the FW — the image failed
    the check at boot, or the FW did not confirm itself and was rolled back, and there is no
    previous FW to start instead — 0x1F57 says 0x02."""
    if answered != PRODUCT_BL or flash_status(link) != 0x02:
        return None
    return ("the bootloader runs again with 0x1F57 = 0x02 — the FW failed the check at boot "
            "or did not confirm itself and was rolled back")


def flash_status(link: Link) -> int | None:
    """0x1F57:01, or None where it cannot be read."""
    try:
        return link.read_int(0x1F57, 1)
    except (NoAnswer, Aborted):
        return None


def update(link: Link, image: bytes, *, start: bool = True,
           phase: Callable[[str], None] = lambda text: None,
           progress: Callable[[int, int], bool] = lambda sent, total: True,
           stop: Callable[[], bool] = lambda: False,
           bootup_timeout: float = BOOTUP_TIMEOUT_S,
           end_timeout: float = END_TIMEOUT_S,
           start_timeout: float = START_TIMEOUT_S) -> Outcome:
    """The whole update of one node. Raises ``UpdateFailed`` for a step that did not do what it
    must, ``Stopped`` when ``stop()`` or ``progress`` asked for it. ``phase`` hears each step
    in words, ``progress`` the bytes of the download.

    ``start=False`` ends after the checks: the node waits in its bootloader with a valid FW."""
    to_bootloader(link, phase=phase, stop=stop, timeout=bootup_timeout)
    phase("flashing")
    try:
        link.download(0x1F50, 1, image,
                      lambda sent, total: progress(sent, total) and not stop(), end_timeout)
    except Aborted as exc:
        status = flash_status(link)
        said = f", 0x1F57 = {status_text(status)}" if status is not None else ""
        raise UpdateFailed("download", f"refused with abort {exc}{said}", exc.code) from exc
    except NoAnswer as exc:
        raise UpdateFailed("download", f"no answer ({str(exc) or 'timeout'})") from exc
    phase("verifying")
    status = flash_status(link)
    if status != 0:
        raise UpdateFailed("status", "0x1F57 not read" if status is None
                           else f"0x1F57 = {status_text(status)}")
    want = zlib.crc32(image)
    try:
        crc = link.read_int(0x1F56, 1)
    except (NoAnswer, Aborted) as exc:
        raise UpdateFailed("crc", f"0x1F56 not read ({str(exc) or 'no answer'})") from exc
    if crc != want:
        raise UpdateFailed("crc", f"0x1F56 = 0x{crc:08X}, the file has 0x{want:08X}")
    if not start:
        return Outcome(crc)
    phase("starting")
    try:
        link.write_u8(0x1F51, 1, START)
    except (NoAnswer, Aborted) as exc:
        raise UpdateFailed("start", f"0x1F51:01 = 1 refused ({str(exc) or 'no answer'})",
                           getattr(exc, "code", None)) from exc
    wait_for(link, PRODUCT_FW, start_timeout, stop, give_up=lambda answered: _back_in_bl(link, answered))
    # A FW answers, but which one: 0x1F56 is the CRC of the slot it runs from. A new FW that
    # failed the check at boot or did not confirm itself was rolled back, and the previous FW
    # answers with the product code all the same.
    try:
        crc = link.read_int(0x1F56, 1)
    except (NoAnswer, Aborted) as exc:
        raise UpdateFailed("boot-up", f"0x1F56 not read from the started FW ({str(exc) or 'no answer'})") from exc
    if crc != want:
        raise UpdateFailed("boot-up", f"the previous FW runs again (0x1F56 = 0x{crc:08X}, the file has "
                           f"0x{want:08X}): the new one failed the check at boot or did not confirm "
                           "itself and was rolled back")
    try:
        version = link.read_text(0x100A, 0)
    except (NoAnswer, Aborted):
        version = "?"
    return Outcome(crc, version)
