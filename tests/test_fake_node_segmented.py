"""The SDO segmented download server of tests/fake_node.py (BL state), driven by python-canopen as the client.

CANopen Bench downloads firmware always segmented with announced size; a Bench-side test runs against this fake.
"""

import itertools
import struct
import threading
import time
import zlib

import can
import canopen
import pytest
from canopen.sdo.exceptions import SdoAbortedError

from images import make_app_image

from fake_node import FakeNode, version_code

_counter = itertools.count()

# python-canopen's WritableStream.close() runs again from __del__ after an aborted initiate (no way to prevent it from
# the outside); that is its noise, not a defect of the fake node.
pytestmark = pytest.mark.filterwarnings("ignore::pytest.PytestUnraisableExceptionWarning")


def _data(n):
    """n bytes that pass the header check of the BL: a make_app_image() cut to exactly n bytes, so that the block and
    buffer boundaries (889, 896, 897 ...) can be hit. Shorter than the 288 bytes of the check: filler for the parts of
    a stream after its first piece, and for size mismatches, which are found before the header is looked at."""
    if n < 288:
        return bytes((i * 7 + 3) & 0xFF for i in range(n))
    return make_app_image(version="0.6.0", payload=n)[:n]


@pytest.fixture
def make():
    """make(state="bl", **fake_kwargs) -> (fake node, python-canopen node); everything is closed afterwards."""
    nodes, networks = [], []
    before = threading.active_count()

    def _make(state="bl", client_timeout=3.0, **kw):
        channel = f"seg_{next(_counter)}"
        fake = FakeNode(channel, state=state, **kw).start()
        nodes.append(fake)
        network = canopen.Network()
        network.connect(interface="virtual", channel=channel)
        networks.append(network)
        node = network.add_node(0x10)
        node.sdo.RESPONSE_TIMEOUT = client_timeout
        return fake, node

    yield _make
    for n in networks:
        n.disconnect()
    for f in nodes:
        f.stop()
        assert f.error is None
    deadline = time.monotonic() + 2
    while threading.active_count() > before and time.monotonic() < deadline:
        time.sleep(0.05)
    assert threading.active_count() <= before, "a thread survived the test"


def _drop(f):
    """Close a stream that the test left open or that failed; errors are expected and ignored."""
    for close in (f.close, f.raw.close):
        try:
            close()
        except Exception:  # noqa: BLE001
            pass


def _status(node):
    return node.sdo.upload(0x1F57, 1)[0]


def _crc(node):
    return int.from_bytes(node.sdo.upload(0x1F56, 1), "little")


@pytest.mark.parametrize("size", [3001, 896, 897, 288])  # 288: the shortest image the header check accepts
def test_good_download(make, size):
    fake, node = make()
    data = _data(size)
    node.sdo.download(0x1F50, 1, data)
    assert fake.received == data
    assert _status(node) == 0
    assert _crc(node) == zlib.crc32(data)


@pytest.mark.parametrize("size", [3001, 896])
def test_open_with_several_writes(make, size):
    fake, node = make()
    data = _data(size)
    with node.sdo.open(0x1F50, 1, "wb", size=len(data), block_transfer=False) as f:
        for i in range(0, len(data), 500):
            f.write(data[i : i + 500])
    assert fake.received == data
    assert _status(node) == 0
    assert _crc(node) == zlib.crc32(data)


def test_download_without_size(make):
    fake, node = make()
    data = _data(1500)
    # python-canopen sends the segmented initiate without size (command 0x20) when size is None
    with node.sdo.open(0x1F50, 1, "wb", size=None, block_transfer=False) as f:
        f.write(data)
    assert fake.received == data
    assert _status(node) == 0
    assert _crc(node) == zlib.crc32(data)


def _open(node, size, block=False):
    return node.sdo.open(0x1F50, 1, "wb", size=size, buffering=7, block_transfer=block)


def _push(f, data):
    """Send `data` (a multiple of 7 bytes) and wait until the node has acknowledged all of it."""
    assert len(data) % 7 == 0
    f.write(data)
    f.flush()


def _good(node, size=1200):
    """A good download first, so that a following failure shows what it changes (0x1F57 = 0, valid FW)."""
    data = _data(size)
    node.sdo.download(0x1F50, 1, data)
    return data


def _wait_state(fake, state, timeout=2.0):
    deadline = time.monotonic() + timeout
    while fake.state != state and time.monotonic() < deadline:
        time.sleep(0.02)
    return fake.state == state


def test_status_busy_only_after_header_handover(make):
    fake, node = make()
    first = _good(node)
    f = _open(node, 2002)
    _push(f, _data(889))  # 127 segments: nothing is handed to the BL yet
    assert fake.flash_status == 0x00
    assert fake.valid and fake.crc == zlib.crc32(first)
    _push(f, _data(7))  # the 128th segment: 896 bytes, the header is accepted
    assert fake.flash_status == 0x01  # error code 0, busy
    assert fake.valid and fake.crc == zlib.crc32(first)  # the download goes into the other slot: the FW slot stays
    assert fake.prev is None
    _push(f, _data(1106))
    f.close()
    assert fake.flash_status == 0x00
    assert fake.valid and fake.crc == zlib.crc32(fake.received)
    assert fake.prev is not None and fake.prev[0] == zlib.crc32(first)  # the old FW is the rollback target


def test_status_untouched_by_initiate(make):
    fake, node = make()
    first = _good(node)
    f = _open(node, 2002)
    assert fake.flash_status == 0x00 and fake.valid and fake.crc == zlib.crc32(first)
    _drop(f)
    assert _status(node) == 0x00


def test_refuse_image(make):
    fake, node = make(refuse_image=True)
    f = _open(node, 3001)
    data = _data(3001)
    sent = 0
    with pytest.raises(SdoAbortedError) as e:
        for i in range(0, 3001 - 3001 % 7, 7):
            _push(f, data[i : i + 7])
            sent = i + 7
    assert e.value.code == 0x08000020
    assert sent == 889  # the 128th segment (bytes 889..895) is the one that is refused
    assert _status(node) == 0x06
    assert fake.received == b""
    _drop(f)


def test_short_image_refused_at_last_segment(make):
    fake, node = make(refuse_image=True)
    with pytest.raises(SdoAbortedError) as e:
        node.sdo.download(0x1F50, 1, _data(100))
    assert e.value.code == 0x08000020
    assert _status(node) == 0x06


def test_size_mismatch_short_image_changes_nothing(make):
    fake, node = make()
    first = _good(node)
    data = _data(100)
    for announced, code in ((90, 0x06070012), (110, 0x06070013)):
        f = _open(node, announced)
        with pytest.raises(SdoAbortedError) as e:
            f.write(data)
            f.close()
        assert e.value.code == code
        assert _status(node) == 0x00  # the BL never saw a byte
        assert fake.received == first
        assert _crc(node) == zlib.crc32(first)
        _drop(f)


def test_size_mismatch_long_image_keeps_the_fw_slot(make):
    fake, node = make()
    first = _good(node)
    data = _data(1001)
    for announced, code in ((990, 0x06070012), (1010, 0x06070013)):
        f = _open(node, announced)
        with pytest.raises(SdoAbortedError) as e:
            f.write(data)
            f.close()
        assert e.value.code == code
        assert _status(node) == 0x02  # the header was accepted, the download is lost; the FW slot stays valid
        assert _crc(node) == zlib.crc32(first)
        assert fake.valid
        _drop(f)
        first = _good(node)


def test_wrong_toggle(make):
    fake, node = make()
    first = _good(node)
    node.sdo.send_request(bytes([0x21, 0x50, 0x1F, 1]) + (100).to_bytes(4, "little"))
    node.sdo.read_response()
    node.sdo.send_request(bytes([0x00 | (1 << 4)]) + b"1234567")  # first segment must have toggle 0
    with pytest.raises(SdoAbortedError) as e:
        node.sdo.read_response()
    assert e.value.code == 0x05030000
    assert _status(node) == 0x00  # not started: unchanged
    assert _crc(node) == zlib.crc32(first)


def test_client_abort_before_header_changes_nothing(make):
    fake, node = make()
    first = _good(node)
    f = _open(node, 3001)
    _push(f, _data(700))
    node.sdo.abort(0x08000000)
    _drop(f)
    time.sleep(0.2)
    assert _status(node) == 0x00
    assert _crc(node) == zlib.crc32(first)


def test_client_abort_after_header_then_good_download(make):
    fake, node = make()
    first = _good(node)
    f = _open(node, 3001)
    _push(f, _data(903))
    assert fake.flash_status == 0x01
    node.sdo.abort(0x08000000)
    _drop(f)
    time.sleep(0.2)
    assert _status(node) == 0x02
    assert fake.valid and fake.crc == zlib.crc32(first)  # the FW slot stays valid
    data = _data(1200)
    node.sdo.download(0x1F50, 1, data)
    assert fake.received == data
    assert _status(node) == 0
    assert _crc(node) == zlib.crc32(data)


def test_new_initiate_drops_open_stream(make):
    fake, node = make()
    _good(node)
    f = _open(node, 3001)
    _push(f, _data(903))
    assert fake.flash_status == 0x01
    data = _data(500)
    node.sdo.download(0x1F50, 1, data)  # the new initiate ends the old stream (0x02), then this one succeeds
    assert fake.received == data
    assert _status(node) == 0
    assert _crc(node) == zlib.crc32(data)
    _drop(f)


def test_stream_timeout_after_header(make):
    fake, node = make()
    first = _good(node)
    f = _open(node, 3001)
    _push(f, _data(903))
    time.sleep(1.4)
    _drop(f)
    assert _status(node) == 0x02
    assert fake.received == _data(1200)  # the old bytes are only a record of the last good download
    assert fake.valid and _crc(node) == zlib.crc32(first)  # the FW slot stays valid
    data = _data(300)
    node.sdo.download(0x1F50, 1, data)
    assert fake.received == data
    assert _status(node) == 0


def test_stream_timeout_before_header_changes_nothing(make):
    fake, node = make()
    first = _good(node)
    f = _open(node, 3001)
    _push(f, _data(700))
    time.sleep(1.4)
    _drop(f)
    assert _status(node) == 0x00
    assert _crc(node) == zlib.crc32(first)
    assert fake.valid


def test_end_delay(make):
    fake, node = make(end_delay_s=1.5, client_timeout=3.0)
    data = _data(2000)
    with _open(node, len(data)) as f:
        f.write(data[:-7])
        f.flush()
        t0 = time.monotonic()
        # the answer to the last segment must take at least end_delay_s
        f.write(data[-7:])
        f.flush()
        t1 = time.monotonic()
    assert fake.received == data
    assert t1 - t0 >= 1.45
    assert _status(node) == 0
    assert _crc(node) == zlib.crc32(data)


def test_fw_state_has_no_1f50(make):
    fake, node = make(state="fw")
    with pytest.raises(SdoAbortedError) as e:
        node.sdo.download(0x1F50, 1, _data(100))
    assert e.value.code == 0x06020000
    assert fake.received == b""


# --- both servers: a refused image leaves the installed FW alone ------------------------------------------------------


def _download(node, data, block):
    if block:
        with node.sdo.open(0x1F50, 1, "wb", size=len(data), block_transfer=True) as f:
            f.write(data)
    else:
        node.sdo.download(0x1F50, 1, data)


@pytest.mark.parametrize("block", [False, True], ids=["segmented", "block"])
def test_refused_image_keeps_installed_fw(make, block):
    fake, node = make()
    first = _data(3001)
    _download(node, first, block)
    assert fake.received == first and _status(node) == 0

    fake.refuse_image = True
    with pytest.raises(SdoAbortedError) as e:
        _download(node, _data(3500), block)
    # python-canopen closes the stream after the abort and the node answers its stray frames with another abort:
    # the refusal is the first exception in the chain
    first_error = e.value
    while isinstance(first_error.__context__, SdoAbortedError):
        first_error = first_error.__context__
    assert first_error.code == 0x08000020
    assert _status(node) == 0x06
    assert _crc(node) == zlib.crc32(first)
    assert fake.received == first

    node.sdo.download(0x1F51, 1, b"\x01")  # the installed FW still starts
    assert fake.writes_1f51 == [1]
    assert _wait_state(fake, "fw")


# --- block server: checks of the SDO server before the last handover ------------------------------------------------
# python-canopen cannot send a block transfer whose length differs from the announced size, so these use raw frames.


def _raw_block(node, announced, data, crc=None):
    """Block download of `data` with raw frames; raises SdoAbortedError when the node aborts."""
    import binascii
    import struct

    node.sdo.send_request(bytes([0xC6, 0x50, 0x1F, 1]) + struct.pack("<I", announced))
    assert node.sdo.read_response()[0] == 0xA4
    chunks = [data[i : i + 7] for i in range(0, len(data), 7)]
    for start in range(0, len(chunks), 127):
        block = chunks[start : start + 127]
        for n, chunk in enumerate(block, 1):
            last = start + n == len(chunks)
            node.sdo.send_request(bytes([n | (0x80 if last else 0)]) + chunk.ljust(7, b"\0"))
        assert node.sdo.read_response()[0] == 0xA2
    unused = 7 - len(chunks[-1])
    node.sdo.send_request(bytes([0xC1 | (unused << 2)]) + struct.pack("<H", binascii.crc_hqx(data, 0) if crc is None else crc) + b"\0" * 5)
    return node.sdo.read_response()


@pytest.mark.parametrize("announced, code", [(2000, 0x06070012), (3000, 0x06070013)])
def test_block_size_mismatch_at_end(make, announced, code):
    fake, node = make()
    first = _good(node)
    with pytest.raises(SdoAbortedError) as e:
        _raw_block(node, announced, _data(2500))  # more than one sub-block (889 bytes)
    assert e.value.code == code
    assert _status(node) == 0x02  # the first sub-block was handed over: the download is lost
    assert _crc(node) == zlib.crc32(first)  # the FW slot stays valid
    assert fake.valid
    assert fake.received == first
    _good(node)  # a following download works at once
    assert _status(node) == 0x00


def test_block_short_size_mismatch_changes_nothing(make):
    fake, node = make()
    first = _good(node)
    with pytest.raises(SdoAbortedError) as e:
        _raw_block(node, 500, _data(600))  # shorter than one sub-block: the BL never saw a byte
    assert e.value.code == 0x06070012
    assert _status(node) == 0x00
    assert _crc(node) == zlib.crc32(first)
    assert fake.valid


def test_block_wrong_crc_at_end(make):
    fake, node = make()
    first = _good(node)
    with pytest.raises(SdoAbortedError) as e:
        _raw_block(node, 2000, _data(2000), crc=0x1234)
    assert e.value.code == 0x05040004
    assert _status(node) == 0x02
    assert _crc(node) == zlib.crc32(first)  # the FW slot stays valid
    assert fake.received == first


def test_block_good_raw(make):
    fake, node = make()
    data = _data(2000)
    assert _raw_block(node, 2000, data)[0] == 0xA1
    assert fake.received == data
    assert _status(node) == 0x00
    assert _crc(node) == zlib.crc32(data)


# --- header check, like bootloader_app/main/bl_image.c ---------------------------------------------------------------


def _first_abort(exc):
    """python-canopen closes the stream after an abort and the node answers its stray frames with another abort: the
    refusal is the innermost SdoAbortedError of the chain."""
    while isinstance(exc.__context__, SdoAbortedError):
        exc = exc.__context__
    return exc


def _patched(data, offset, new):
    return data[:offset] + new + data[offset + len(new) :]


def _bad_images():
    good = make_app_image(version="0.6.0", payload=3001)
    return {
        "other project": make_app_image(version="0.6.0", project="candidate_xx", payload=3001),
        "bootloader image": make_app_image(version="0.6.0", project="candidate_bl", payload=3001),
        "project name prefix": make_app_image(version="0.6.0", project="candidate_fw2", payload=3001),
        "garbage": bytes((i * 31 + 7) & 0xFF for i in range(3001)),
        "image magic": _patched(good, 0, b"\xe8"),
        "chip": _patched(good, 12, b"\x05\x00"),  # ESP32-S3
        "descriptor magic": _patched(good, 32, b"\x00"),
    }


@pytest.mark.parametrize("name", list(_bad_images()))
def test_header_check_refuses_at_128th_segment(make, name):
    fake, node = make()
    first = _good(node)
    data = _bad_images()[name]
    f = _open(node, len(data))
    sent = 0
    with pytest.raises(SdoAbortedError) as e:
        for i in range(0, len(data) - len(data) % 7, 7):
            _push(f, data[i : i + 7])
            sent = i + 7
    assert _first_abort(e.value).code == 0x08000020
    assert sent == 889  # the 128th segment is the one that is refused
    assert _status(node) == 0x06
    assert fake.valid  # the installed FW stays
    assert fake.received == first
    assert _crc(node) == zlib.crc32(first)
    _drop(f)
    node.sdo.download(0x1F50, 1, _data(500))  # and a good image is taken at once
    assert _status(node) == 0x00


@pytest.mark.parametrize("size", [287, 100, 7])
def test_image_shorter_than_header_check_is_refused(make, size):
    fake, node = make()
    first = _good(node)
    with pytest.raises(SdoAbortedError) as e:
        node.sdo.download(0x1F50, 1, make_app_image()[:size])  # a good start, but the 288 bytes are not there
    assert _first_abort(e.value).code == 0x08000020
    assert _status(node) == 0x06
    assert fake.valid and fake.received == first
    assert _crc(node) == zlib.crc32(first)


def test_header_check_in_block_download(make):
    fake, node = make()
    first = _good(node)
    data = make_app_image(project="candidate_xx", payload=3001)
    with pytest.raises(SdoAbortedError) as e:
        _download(node, data, True)
    assert _first_abort(e.value).code == 0x08000020
    assert _status(node) == 0x06
    assert fake.valid and fake.received == first


# --- identity ---------------------------------------------------------------------------------------------------------


def _u32(node, index, sub):
    return int.from_bytes(node.sdo.upload(index, sub), "little")


def test_identity_in_fw_state(make):
    fake, node = make(state="fw", fw_version="1.2.3", bl_version="0.0.9", serial=0xCAFE0001)
    assert _u32(node, 0x1018, 1) == 0
    assert _u32(node, 0x1018, 2) == 0x43440001
    assert _u32(node, 0x1018, 3) == 0x010203
    assert _u32(node, 0x1018, 4) == 0xCAFE0001
    assert node.sdo.upload(0x1008, 0) == b"CANdidate FW"
    assert _u32(node, 0x2000, 3) == 0x010203  # the running FW is the installed one
    assert node.sdo.upload(0x2000, 4) == b"\x01"


def test_identity_in_bl_state(make):
    fake, node = make(state="bl", fw_version="1.2.3", bl_version="0.0.9", serial=0xCAFE0001)
    assert _u32(node, 0x1018, 1) == 0
    assert _u32(node, 0x1018, 2) == 0x43440002
    assert _u32(node, 0x1018, 3) == 0x000009
    assert _u32(node, 0x1018, 4) == 0xCAFE0001
    assert node.sdo.upload(0x1008, 0) == b"CANdidate BL"
    assert _u32(node, 0x2000, 3) == 0  # no valid FW
    assert node.sdo.upload(0x2000, 4) == b"\x02"


def test_default_versions(make):
    fake, node = make(state="bl")
    assert _u32(node, 0x1018, 3) == version_code("1.0.0")
    assert _u32(node, 0x1018, 4) == 0x12345678
    fake_fw, node_fw = make(state="fw")
    assert _u32(node_fw, 0x1018, 3) == version_code("1.0.0")


def test_installed_version_follows_the_image(make):
    fake, node = make(state="bl")
    assert _u32(node, 0x2000, 3) == 0
    node.sdo.download(0x1F50, 1, make_app_image(version="0.7.3", payload=2000))
    assert _u32(node, 0x2000, 3) == version_code("0.7.3")
    assert node.sdo.upload(0x2000, 4) == b"\x02"
    fake.refuse_image = True
    with pytest.raises(SdoAbortedError):
        node.sdo.download(0x1F50, 1, make_app_image(version="0.8.0", payload=2000))
    assert _u32(node, 0x2000, 3) == version_code("0.7.3")  # the refused image changes nothing


# --- 0x1F51 in the BL ---------------------------------------------------------------------------------------------------


def test_start_without_valid_fw_is_refused_with_device_state(make):
    fake, node = make(state="bl")
    with pytest.raises(SdoAbortedError) as e:
        node.sdo.download(0x1F51, 1, b"\x01")
    assert e.value.code == 0x08000022
    assert fake.state == "bl"


def _wait_bootups(fake, count, timeout=2.0):
    deadline = time.monotonic() + timeout
    while fake.bootups < count and time.monotonic() < deadline:
        time.sleep(0.02)


def _drain(bus, seconds=0.3):
    """The frames on the bus for a while, as (id, data)."""
    frames = []
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        msg = bus.recv(timeout=0.05)
        if msg is not None:
            frames.append((msg.arbitration_id, bytes(msg.data)))
    return frames


def test_rollback_to_the_previous_fw(make):
    """The started FW does not confirm itself: the IDF bootloader runs the previous FW again; the rolled-back image
    becomes the other slot and the node reports it with an EMCY and a reset."""
    fake, node = make(state="fw", rollback=True)
    old_version = fake.fw_version
    image = _data(2000)
    # a second client on the bus only listens, for the EMCY frames
    listener = can.Bus(interface="virtual", channel=fake.channel, receive_own_messages=False)
    try:
        node.sdo.download(0x1F51, 1, b"\x00")  # FW -> BL
        _wait_bootups(fake, 1)
        assert fake.state == "bl"
        node.sdo.download(0x1F50, 1, image)
        assert _status(node) == 0x00
        node.sdo.download(0x1F51, 1, b"\x01")  # answered; the new FW does not confirm itself
        _wait_bootups(fake, 2)
        frames = _drain(listener)
    finally:
        listener.shutdown()
    assert fake.states == ["fw", "bl", "fw"]
    assert fake.bootups == 2
    assert fake.state == "fw"
    assert fake.valid and fake.crc == 0 and fake.fw_version == old_version
    assert _crc(node) == 0
    assert node.sdo.upload(0x100A, 0) == old_version.encode()
    assert _u32(node, 0x1018, 2) == 0x43440001
    assert fake.prev == (zlib.crc32(image), fake.prev[1])  # the rolled-back image is the other slot
    new_crc = zlib.crc32(image)
    assert (0x80 + 0x10, struct.pack("<HBBI", 0x6200, 0x00, 0x41, new_crc)) in frames
    assert (0x80 + 0x10, struct.pack("<HBBI", 0x0000, 0x00, 0x41, new_crc)) in frames
    emcy = [d for cob, d in frames if cob == 0x90]
    assert len(emcy) == 2 and emcy[0][:2] == struct.pack("<H", 0x6200)  # the report first, the reset right after it


def test_rollback_without_a_previous_fw(make):
    """No previous FW: the IDF bootloader rolls back into the BL, without a valid FW."""
    fake, node = make(state="bl", rollback=True)
    node.sdo.download(0x1F50, 1, _data(2000))
    assert _status(node) == 0x00
    node.sdo.download(0x1F51, 1, b"\x01")  # answered
    _wait_bootups(fake, 1)
    assert fake.bootups == 1  # the BL's boot-up
    assert fake.state == "bl"
    assert "fw" not in fake.states
    assert not fake.valid
    assert _status(node) == 0x02
    assert _u32(node, 0x2000, 3) == 0
    with pytest.raises(SdoAbortedError) as e:  # a second start is refused: there is no valid FW any more
        node.sdo.download(0x1F51, 1, b"\x01")
    assert e.value.code == 0x08000022


def test_aborted_download_leaves_the_old_fw_startable(make):
    """After an abort behind the accepted header 0x1F57 = 0x02, and the FW slot is still valid: 0x1F51 = 1 starts it."""
    fake, node = make(state="fw")
    old_version = fake.fw_version
    node.sdo.download(0x1F51, 1, b"\x00")
    _wait_bootups(fake, 1)
    assert fake.state == "bl"
    f = _open(node, 3001)
    _push(f, _data(903))  # the header is accepted
    assert _status(node) == 0x01
    node.sdo.abort(0x08000000)
    _drop(f)
    time.sleep(0.2)
    assert _status(node) == 0x02
    assert _crc(node) == 0
    assert _u32(node, 0x2000, 3) == version_code(old_version)
    node.sdo.download(0x1F51, 1, b"\x01")
    _wait_bootups(fake, 2)
    assert fake.state == "fw"
    assert fake.states == ["fw", "bl", "fw"]
    assert fake.valid and fake.crc == 0
    assert _crc(node) == 0
    assert node.sdo.upload(0x100A, 0) == old_version.encode()
