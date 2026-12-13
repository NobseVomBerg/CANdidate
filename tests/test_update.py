"""tools/update.py against the simulated node (tests/fake_node.py) on python-can's virtual bus."""

import itertools
import threading
import zlib

import pytest
from images import make_app_image

import fake_node
import update

_counter = itertools.count()


def make_image(payload):
    """An app image of project candidate_fw, version 0.6.0, with `payload` bytes in its second segment."""
    return make_app_image(version="0.6.0", payload=payload)


def exact_image(size):
    """An image cut to exactly `size` bytes (at least the 288 of the header check), for the block boundaries. The
    simulated node looks at the header only."""
    return make_app_image(version="0.6.0", payload=size)[:size]


@pytest.fixture
def channel():
    return f"cdtest_{next(_counter)}"


@pytest.fixture
def run_update(channel, tmp_path, monkeypatch, capsys):
    """run_update(image_bytes, state=..., extra_args=[], **node_switches) -> (exit code, node, captured text)"""
    nodes = []

    def run(image, state="fw", extra_args=(), **switches):
        path = tmp_path / "candidate_fw.bin"
        path.write_bytes(image)
        node = fake_node.FakeNode(channel, state=state, **switches).start()
        nodes.append(node)
        argv = ["update.py", "--interface", "virtual", "--channel", channel, "--node", "0x10", *extra_args, str(path)]
        monkeypatch.setattr("sys.argv", argv)
        code = update.main()
        node.stop()
        out = capsys.readouterr()
        return code, node, out.out + out.err

    yield run
    for n in nodes:
        n.stop()
    # no thread of the fake node may survive
    assert not [t for t in threading.enumerate() if t.name == "fake-node"]
    for n in nodes:
        assert n.error is None, n.error


@pytest.mark.parametrize("size", [3001, 4096, 7 * 127 * 3 + 5])
def test_update_from_fw(run_update, size):
    image = make_image(size)
    code, node, out = run_update(image, state="fw")
    assert code == 0, out
    assert node.states == ["fw", "bl", "fw"]
    assert node.received == image
    assert node.writes_1f51 == [0, 1]
    assert "firmware 0.6.0 runs" in out  # 0x100A of the FW that was just installed


def test_update_from_bl(run_update):
    image = make_image(5003)
    code, node, out = run_update(image, state="bl")
    assert code == 0, out
    assert node.states == ["bl", "fw"]
    assert node.received == image
    assert node.writes_1f51 == [1]


def test_block_boundary(run_update):
    image = exact_image(7 * 127 * 2)
    code, node, out = run_update(image, state="bl")
    assert code == 0, out
    assert node.received == image
    assert len(node.received) == 7 * 127 * 2


def test_single_sub_block_boundary(run_update):
    image = exact_image(7 * 127)
    code, node, out = run_update(image, state="bl")
    assert code == 0, out
    assert node.received == image


def test_no_start(run_update):
    image = make_image(2500)
    code, node, out = run_update(image, state="bl", extra_args=["--no-start"])
    assert code == 0, out
    assert node.state == "bl"
    assert node.writes_1f51 == []
    assert node.received == image
    assert node.crc == zlib.crc32(image)


def test_no_start_from_fw(run_update):
    image = make_image(2500)
    code, node, out = run_update(image, state="fw", extra_args=["--no-start"])
    assert code == 0, out
    assert node.state == "bl"
    assert node.writes_1f51 == [0]


def test_refused_image(run_update):
    code, node, out = run_update(make_image(3001), state="bl", refuse_image=True)
    assert code == 1, out
    assert node.flash_status == 0x06
    assert node.writes_1f51 == []
    assert node.state == "bl"
    assert "failed at download" in out and "0x08000020" in out


def test_wrong_crc(run_update):
    code, node, out = run_update(make_image(3001), state="bl", wrong_crc=True)
    assert code == 1, out
    assert node.writes_1f51 == []  # no start command
    assert "failed at crc" in out
    assert node.state == "bl"


def test_rollback_to_the_previous_fw(run_update, monkeypatch):
    """The new FW does not confirm itself and the IDF bootloader runs the previous one again: update.py compares 0x1F56
    of the started FW with the file's CRC, finds the old one and fails, saying so. (Target behaviour: it needs the
    plugin's download sequence change of the Bench session.)"""
    monkeypatch.setattr(update, "BOOTUP_TIMEOUT_S", 1.0)
    image = make_image(3001)
    code, node, out = run_update(image, state="fw", rollback=True)
    assert code == 1, out
    assert "previous" in out and "runs again" in out
    assert node.writes_1f51 == [0, 1]
    assert node.received == image
    assert node.state == "fw"
    assert node.valid and node.crc == 0  # the old FW with its CRC
    assert node.prev is not None and node.prev[0] == zlib.crc32(image)  # the rolled-back image is the other slot


def test_rollback_without_a_previous_fw(run_update, monkeypatch):
    """No previous FW to go back to: the BL answers again, without a valid FW."""
    monkeypatch.setattr(update, "BOOTUP_TIMEOUT_S", 1.0)
    image = make_image(3001)
    code, node, out = run_update(image, state="bl", rollback=True)
    assert code == 1, out
    assert node.writes_1f51 == [1]
    assert node.received == image
    assert node.state == "bl"
    assert node.flash_status == 0x02
    assert not node.valid


def test_local_check_refuses_bootloader_image(run_update):
    code, node, out = run_update(make_app_image(project="candidate_bl", payload=3001), state="fw")
    assert code == 1, out
    assert "candidate_bl" in out
    assert node.sdo_requests == 0 and node.received == b"" and node.writes_1f51 == []
    assert node.states == ["fw"]


def test_local_check_refuses_garbage(run_update):
    code, node, out = run_update(bytes((i * 31 + 7) & 0xFF for i in range(5000)), state="fw")
    assert code == 1, out
    assert "not an ESP32 app image" in out
    assert node.sdo_requests == 0 and node.received == b"" and node.writes_1f51 == []


def test_unknown_product(run_update, monkeypatch):
    """Negative: a node that is neither the FW nor the BL is not touched."""
    monkeypatch.setattr(fake_node, "PRODUCT_BL", 0x12345678)
    code, node, out = run_update(make_image(100), state="bl")
    assert code == 1, out
    assert node.received == b""
    assert "no CANdidate" in out


def test_link_stop_ends_the_transfer(channel):
    """progress() returning False: Stopped, the node ends the stream (0x1F57 = 0x02), a new download works."""
    import canopen
    from cob_candidate.download import Stopped

    node = fake_node.FakeNode(channel, state="bl").start()
    network = canopen.Network()
    network.connect(interface="virtual", channel=channel)
    try:
        link = update.CanopenLink(network, 0x10)
        with pytest.raises(Stopped):
            link.download(0x1F50, 1, make_image(20000), lambda sent, total: sent < 10000, 5.0)
        assert link._sdo.RESPONSE_TIMEOUT == update.SDO_TIMEOUT_S
        link.download(0x1F50, 1, make_image(3001), lambda sent, total: True, 5.0)
        assert node.received == make_image(3001)
        assert link.read_int(0x1F57, 1) == 0
    finally:
        network.disconnect()
        node.stop()
    assert node.error is None
