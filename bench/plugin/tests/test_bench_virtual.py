"""The plugin in a bench on a real CanopenBus: python-can's virtual bus and the simulated node of
the repository's tests/fake_node.py. This is the bench's own segmented download against the
bootloader's SDO server, frame by frame."""
from __future__ import annotations

import asyncio
import itertools

import pytest

pytest.importorskip("canopen_bench")

import canopen_bench.core as core  # noqa: E402
import fake_node  # noqa: E402
from canopen_bench.bus import canopen_bus as cb  # noqa: E402
from canopen_bench.bus.canopen_bus import CanopenBus  # noqa: E402
from canopen_bench.core import Bench  # noqa: E402
from canopen_bench.db import Db  # noqa: E402
from images import make_app_image  # noqa: E402

from cob_candidate.plugin import CandidatePlugin  # noqa: E402
from cob_candidate.steps import DownloadStep, WaitAppStep  # noqa: E402

NODE = fake_node.NODE_ID
_channels = itertools.count()


@pytest.fixture
def image():
    return make_app_image(version="0.7.0", payload=6000)   # not the version fake_node runs


@pytest.fixture
def make(tmp_path, image, monkeypatch):
    """make(**fake_node switches) -> (bench, node): a bench connected to a simulated node on a
    virtual bus of its own, scanned, with candidate_fw.bin in its firmware folder."""
    monkeypatch.setattr(cb, "_SCAN_SETTLE_S", 0.1)
    folder = tmp_path / "firmware"
    folder.mkdir()
    (folder / "candidate_fw.bin").write_bytes(image)
    made = []

    def build(**switches):
        channel = f"cob_candidate_{next(_channels)}"
        node = fake_node.FakeNode(channel, **switches).start()
        bench = Bench(Db(tmp_path / f"v{len(made)}.db"),
                      bus=CanopenBus(extra_backends={"ixxat": ("virtual", channel)}),
                      plugins=[CandidatePlugin()])
        made.append((bench, node))
        bench.dispatch("set_adapter", {"adapter": "ixxat"})
        bench.dispatch("connect_toggle", {})
        assert bench.connected
        bench.paths["fw"] = str(folder)
        bench.scan_range = (NODE, NODE)

        async def scan():
            bench.dispatch("scan", {})
            await asyncio.wait(set(bench._tasks), timeout=10)
        asyncio.run(scan())
        assert [d["node"] for d in bench.devices] == [NODE]
        return bench, node

    yield build
    for bench, node in made:
        if bench.connected:
            bench.dispatch("connect_toggle", {})
        node.stop()


def _swdl(bench):
    return asyncio.run(bench._swdl_download("candidate_fw.bin", [NODE], "sdo", lambda: False))


def _step(bench, **val):
    step = DownloadStep()
    assert step.validate(val) is None
    return asyncio.run(step.execute(bench, bench.bus, NODE, val, {}, {}))


def test_an_update_from_the_fw_over_the_wire(make, image):
    bench, node = make()
    verdict, said = _swdl(bench)
    assert verdict == "ok", said
    assert node.states == ["fw", "bl", "fw"] and node.writes_1f51 == [0, 1]
    assert node.crc == fake_node.zlib.crc32(image) and node.flash_status == 0x00
    assert any("runs 0.7.0 now" in log["msg"] for log in bench.logs)   # the image's version


def test_an_update_from_the_bootloader_writes_no_stop(make):
    bench, node = make(state="bl")
    verdict, said = _swdl(bench)
    assert verdict == "ok", said
    assert node.writes_1f51 == [1]


def test_a_slow_check_at_the_end_is_waited_for(make):
    bench, node = make(end_delay_s=1.5)       # longer than the bench's own SDO timeout
    verdict, said = _swdl(bench)
    assert verdict == "ok", said


def test_a_wrong_crc_fails_the_check(make):
    bench, node = make(wrong_crc=True)
    verdict, said = _swdl(bench)
    assert verdict == "fail" and "crc: 0x1F56" in said, said


def test_a_refused_image_is_reported_with_the_nodes_own_abort(make):
    bench, node = make(refuse_image=True)
    verdict, said = _swdl(bench)
    assert verdict == "fail" and "abort 0x08000020" in said, said
    verdict, said = _step(bench, file="candidate_fw.bin", expect_abort="0x08000020",
                          expect_status="0x06")
    assert verdict == "ok", said


def test_a_download_stopped_halfway_leaves_the_installed_fw(make):
    bench, node = make()
    crc_before = node.crc
    verdict, said = _step(bench, file="candidate_fw.bin", stop_at="50%", expect_status="0x02")
    assert verdict == "ok", said
    assert bench.bus.sdo_write(NODE, "0x1F51", "01", "0x01").ok    # it still starts
    assert _until(lambda: node.state == "fw")
    assert node.crc == crc_before
    verdict, said = _swdl(bench)                # and a good update right after it
    assert verdict == "ok", said


def _dev(bench):
    return next(d for d in bench.devices if d["node"] == NODE)


def _until(check, timeout=5.0):
    """What the tick loop does, until ``check()`` holds: drain the frames, read again what is
    due after a boot-up."""
    import time
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if check():
            return True
        time.sleep(0.05)
    return check()


def test_the_eds_follows_the_app_after_its_boot_up(make, monkeypatch):
    monkeypatch.setattr(core, "EDS_RECHECK_S", 0.0)
    bench, node = make()
    assert (_dev(bench)["ident"], _dev(bench)["eds"]) == ("0x0·0x43440001", "candidate_fw.eds")

    def settled(eds):
        bench._drain_frames()
        bench._recheck_eds()
        return _dev(bench)["eds"] == eds
    assert bench.bus.sdo_write(NODE, "0x1F51", "01", "0x00").ok
    assert _until(lambda: settled("candidate_bl.eds"))
    assert _dev(bench)["name"] == "CANdidate BL"
    assert bench.bus.sdo_write(NODE, "0x1F51", "01", "0x01").ok
    assert _until(lambda: settled("candidate_fw.eds"))


def test_a_rollback_is_told_at_once(make):
    import time
    bench, node = make(rollback=True)
    started = time.monotonic()
    verdict, said = _swdl(bench)
    assert verdict == "fail" and "previous FW runs again" in said and "rolled back" in said, said
    assert time.monotonic() - started < 8      # not the time the FW is waited for


def test_a_rollback_without_a_previous_fw_ends_in_the_bootloader(make):
    import time
    bench, node = make(state="bl", rollback=True)    # no valid FW before the download
    started = time.monotonic()
    verdict, said = _swdl(bench)
    assert verdict == "fail" and "the bootloader runs again with 0x1F57 = 0x02" in said, said
    assert time.monotonic() - started < 8


def test_wait_app_waits_through_the_restart(make):
    bench, node = make()
    assert bench.bus.sdo_write(NODE, "0x1F51", "01", "0x00").ok
    step = WaitAppStep()
    verdict, said = asyncio.run(step.execute(bench, bench.bus, NODE, {"app": "bl"}, {}, {}))
    assert verdict == "ok", said
    assert node.states == ["fw", "bl"]
