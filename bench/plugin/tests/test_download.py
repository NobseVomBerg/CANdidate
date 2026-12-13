"""Unit tests of cob_candidate.download with an in-memory simulated node."""
import zlib

import pytest
from images import make_app_image

from cob_candidate import download
from cob_candidate.download import (
    PRODUCT_BL,
    PRODUCT_FW,
    START,
    STOP,
    Aborted,
    NoAnswer,
    Outcome,
    Stopped,
    UpdateFailed,
    update,
)

IMAGE = make_app_image("0.6.0")
FW_VERSION = "0.5.0"


class FakeLink:
    """A node that runs "fw" or "bl", behind the Link protocol of download.py."""

    def __init__(self, running="fw", valid_program=True):
        self.running = running
        self.valid = valid_program
        self.silent = 0          # reads of 0x1018:02 that raise NoAnswer
        self.writes = []         # (index, sub, value)
        self.phases = []
        self.stored = b""
        self.product_override = None
        self.download_abort = None
        self.status = None       # forced 0x1F57:01 answer
        self.crc_override = None
        self.crc_in_fw = None    # 0x1F56:01 of the FW that answers after the start
        self.never_starts = False
        self.never_boots = False
        self.sleeps = []
        self.progress_calls = []

    def _switch(self, to):
        self.running = to
        self.silent = 2

    def read_int(self, index, sub):
        if (index, sub) == (0x1018, 2):
            if self.silent:
                self.silent -= 1
                raise NoAnswer("restarting")
            if self.never_boots and self.running == "bl" and self.writes:
                raise NoAnswer("dead")
            if self.product_override is not None:
                return self.product_override
            return PRODUCT_FW if self.running == "fw" else PRODUCT_BL
        if (index, sub) == (0x1F57, 1):
            if self.status is not None:
                return self.status
            return 0x00 if self.valid else 0x02
        if (index, sub) == (0x1F56, 1):
            if self.running == "fw" and self.crc_in_fw is not None:
                return self.crc_in_fw
            if self.crc_override is not None:
                return self.crc_override
            return zlib.crc32(self.stored)
        raise Aborted(0x06020000)

    def read_text(self, index, sub):
        if (index, sub) == (0x100A, 0):
            return FW_VERSION
        raise Aborted(0x06020000)

    def write_u8(self, index, sub, value):
        self.writes.append((index, sub, value))
        if (index, sub) == (0x1F51, 1):
            if value == STOP and self.running == "fw":
                self._switch("bl")
                if self.never_boots:
                    self.silent = 10 ** 9
            elif value == START and self.running == "bl" and self.valid:
                self._switch("fw")
                if self.never_starts:
                    self.silent = 10 ** 9

    def download(self, index, sub, data, progress, timeout):
        assert (index, sub) == (0x1F50, 1)
        if self.download_abort is not None:
            raise Aborted(self.download_abort)
        sent = 0
        while sent < len(data):
            sent = min(sent + 7, len(data))
            self.progress_calls.append((sent, len(data)))
            if not progress(sent, len(data)):
                raise Stopped()
        self.stored = bytes(data)
        self.valid = True

    def sleep(self, seconds):
        self.sleeps.append(seconds)


def run(link, **kw):
    return update(link, IMAGE, phase=link.phases.append, **kw)


def test_update_from_fw():
    link = FakeLink("fw")
    out = run(link)
    stops = [w for w in link.writes if w[:2] == (0x1F51, 1)]
    assert [w[2] for w in stops] == [STOP, START]
    assert link.phases == ["to bootloader", "flashing", "verifying", "starting"]
    assert out == Outcome(zlib.crc32(IMAGE), FW_VERSION)
    assert out.crc == zlib.crc32(IMAGE)
    assert link.stored == IMAGE
    assert link.running == "fw"
    assert link.sleeps  # the switch took polls


def test_update_reports_progress_in_pieces():
    link = FakeLink("bl")
    seen = []
    run(link, progress=lambda sent, total: seen.append((sent, total)) or True)
    assert seen[0] == (7, len(IMAGE))
    assert seen[-1] == (len(IMAGE), len(IMAGE))


def test_update_from_bootloader():
    link = FakeLink("bl")
    out = run(link)
    assert (0x1F51, 1, STOP) not in link.writes
    assert (0x1F51, 1, START) in link.writes
    assert "to bootloader" not in link.phases
    assert out.crc == zlib.crc32(IMAGE)
    assert out.version == FW_VERSION


@pytest.mark.parametrize("product", [0x12345678, 0])
def test_foreign_product_refused(product):
    link = FakeLink("fw")
    link.product_override = product
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert err.value.step == "identity"
    assert link.writes == []


def test_identity_unreadable():
    link = FakeLink("fw")
    link.silent = 5
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert err.value.step == "identity"


def test_download_aborted():
    link = FakeLink("bl")
    link.download_abort = 0x08000020
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert err.value.step == "download"
    assert err.value.abort == 0x08000020
    assert download.status_text(0x00) in err.value.reason


def test_download_aborted_with_other_status():
    link = FakeLink("bl", valid_program=False)
    link.download_abort = 0x08000020
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert "0x02 no valid program" in err.value.reason


def test_status_not_valid():
    link = FakeLink("bl")
    link.status = 0x06
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert err.value.step == "status"
    assert "0x06" in err.value.reason
    assert (0x1F51, 1, START) not in link.writes


def test_crc_mismatch():
    link = FakeLink("bl")
    link.crc_override = 0xDEADBEEF
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert err.value.step == "crc"
    assert "DEADBEEF" in err.value.reason
    assert (0x1F51, 1, START) not in link.writes


def test_start_false():
    link = FakeLink("fw")
    out = run(link, start=False)
    assert (0x1F51, 1, START) not in link.writes
    assert out.version == ""
    assert out.crc == zlib.crc32(IMAGE)
    assert "starting" not in link.phases
    assert link.running == "bl"


def test_progress_false_stops():
    link = FakeLink("bl")
    with pytest.raises(Stopped):
        run(link, progress=lambda sent, total: sent < 50)
    assert (0x1F51, 1, START) not in link.writes


def test_stop_while_waiting_for_bootloader():
    link = FakeLink("fw")
    with pytest.raises(Stopped):
        run(link, stop=lambda: True)
    assert "flashing" not in link.phases


def test_bootloader_never_answers():
    link = FakeLink("fw")
    link.never_boots = True
    import time
    began = time.monotonic()
    with pytest.raises(UpdateFailed) as err:
        run(link, bootup_timeout=0.3)
    assert err.value.step == "boot-up"
    assert time.monotonic() - began < 2
    assert "flashing" not in link.phases


def test_a_rolled_back_fw_is_told_by_its_crc():
    """The new FW did not confirm itself and the IDF bootloader started the previous one: it
    answers with the FW's product code, but 0x1F56 is the CRC of its own image."""
    link = FakeLink("fw")
    link.crc_in_fw = 0x0BADF00D
    with pytest.raises(UpdateFailed) as err:
        run(link)
    assert err.value.step == "boot-up"
    assert "previous FW runs again" in err.value.reason and "0x0BADF00D" in err.value.reason


def test_the_start_is_waited_for_with_its_own_timeout():
    link = FakeLink("bl")
    link.never_starts = True
    with pytest.raises(UpdateFailed) as err:
        run(link, bootup_timeout=5, start_timeout=0.3)
    assert err.value.step == "boot-up" and "within 0.3 s" in err.value.reason
    assert download.START_TIMEOUT_S > 10    # longer than the FW's confirm timeout
