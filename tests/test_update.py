"""tools/update.py against the simulated node (tests/fake_node.py) on python-can's virtual bus."""

import itertools
import threading
import zlib

import pytest

import fake_node
import update

_counter = itertools.count()


def make_image(size):
    # pseudo-random but reproducible bytes, starts like an IDF image
    data = bytearray(b"\xe9")
    x = 12345
    while len(data) < size:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        data.append((x >> 16) & 0xFF)
    return bytes(data[:size])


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
    assert "0.4.0" in out


def test_update_from_bl(run_update):
    image = make_image(5003)
    code, node, out = run_update(image, state="bl")
    assert code == 0, out
    assert node.states == ["bl", "fw"]
    assert node.received == image
    assert node.writes_1f51 == [1]


def test_block_boundary(run_update):
    image = make_image(7 * 127 * 2)
    code, node, out = run_update(image, state="bl")
    assert code == 0, out
    assert node.received == image
    assert len(node.received) == 7 * 127 * 2


def test_single_sub_block_boundary(run_update):
    image = make_image(7 * 127)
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
    assert "SDO abort" in out


def test_wrong_crc(run_update):
    code, node, out = run_update(make_image(3001), state="bl", wrong_crc=True)
    assert code == 1, out
    assert node.writes_1f51 == []  # no start command
    assert "does not report a valid program" in out
    assert node.state == "bl"


def test_missing_bootup(run_update, monkeypatch):
    monkeypatch.setattr(update, "BOOTUP_TIMEOUT_S", 0.6)
    code, node, out = run_update(make_image(3001), state="bl", no_bootup=True)
    assert code == 1, out
    assert node.writes_1f51 == [1]
    assert node.received == make_image(3001)


def test_unknown_product(run_update, monkeypatch):
    """Negative: a node that is neither the FW nor the BL is not touched."""
    monkeypatch.setattr(fake_node, "PRODUCT_BL", 0x12345678)
    code, node, out = run_update(make_image(100), state="bl")
    assert code == 1, out
    assert node.received == b""
    assert "unexpected product code" in out
