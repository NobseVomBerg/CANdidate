"""Unit tests of cob_candidate.image."""
import zlib
from pathlib import Path

import pytest
from images import make_app_image

from cob_candidate import image
from cob_candidate.image import (
    HEAD_SIZE,
    read_image,
    version_code,
    version_text,
    whole_image_fault,
    with_project,
)

FIRMWARE = Path(r"C:\Projects\CANdidate\firmware")


def test_read_image_fields():
    data = make_app_image("0.6.0", "candidate_fw")
    info = read_image(data)
    assert info is not None
    assert info.project == "candidate_fw"
    assert info.version == "0.6.0"
    assert info.built == "Dec  6 2026 12:00:00"
    assert info.idf == "v6.1.1"
    assert info.size == len(data)
    assert info.crc32 == zlib.crc32(data)


def test_read_image_too_short():
    data = make_app_image()
    assert read_image(data[:HEAD_SIZE - 1]) is None
    assert read_image(b"") is None
    assert read_image(data[:HEAD_SIZE]) is not None


def test_read_image_wrong_first_byte():
    data = bytearray(make_app_image())
    data[0] = 0xE8
    assert read_image(bytes(data)) is None


def test_read_image_other_chip():
    data = bytearray(make_app_image())
    data[12] = 5  # ESP32-C3 class chip id
    assert read_image(bytes(data)) is None
    data = bytearray(make_app_image())
    data[13] = 1
    assert read_image(bytes(data)) is None


def test_read_image_wrong_descriptor_magic():
    data = bytearray(make_app_image())
    data[image.DESC_OFFSET] ^= 0xFF
    assert read_image(bytes(data)) is None


def test_whole_image_fault_none_for_intact():
    assert whole_image_fault(make_app_image()) is None


def test_whole_image_fault_not_an_image():
    assert isinstance(whole_image_fault(b"\0" * 10), str)


def test_whole_image_fault_cut_short():
    fault = whole_image_fault(make_app_image()[:-10])
    assert isinstance(fault, str) and fault


def test_whole_image_fault_payload_byte_flipped():
    data = bytearray(make_app_image())
    data[HEAD_SIZE + 100] ^= 0x01
    fault = whole_image_fault(bytes(data))
    assert isinstance(fault, str) and "checksum" in fault


def test_whole_image_fault_last_byte_flipped():
    data = bytearray(make_app_image())
    data[-1] ^= 0x01
    fault = whole_image_fault(bytes(data))
    assert isinstance(fault, str) and "SHA-256" in fault


def test_whole_image_fault_extra_byte():
    fault = whole_image_fault(make_app_image() + b"\0")
    assert isinstance(fault, str) and "bytes" in fault


def test_with_project():
    data = make_app_image("1.2.3", "candidate_fw")
    other = with_project(data, "other_device")
    info = read_image(other)
    assert info.project == "other_device"
    assert info.version == "1.2.3"
    assert len(other) == len(data)


def test_with_project_name_limit():
    data = make_app_image()
    assert read_image(with_project(data, "x" * 31)).project == "x" * 31
    with pytest.raises(ValueError):
        with_project(data, "x" * 32)
    with pytest.raises(ValueError):
        with_project(data, "x" * 40)


@pytest.mark.parametrize("text,code", [("0.5.0", 0x000500), ("1.2.3", 0x010203),
                                       ("0.0.0", 0), ("255.255.255", 0xFFFFFF)])
def test_version_code_and_text(text, code):
    assert version_code(text) == code
    assert version_text(code) == text


def test_version_round_trip():
    for text in ("0.6.0", "3.14.15", "10.0.1"):
        assert version_text(version_code(text)) == text


def test_version_code_rejects_garbage():
    with pytest.raises(ValueError):
        version_code("1.2")
    with pytest.raises(ValueError):
        version_code("a.b.c")


BUILT = FIRMWARE / "build" / "candidate_fw.bin"


@pytest.mark.skipif(not BUILT.exists(), reason="firmware not built")
def test_built_firmware_image():
    data = BUILT.read_bytes()
    info = read_image(data)
    assert info is not None
    assert info.project == "candidate_fw"
    assert info.version == (FIRMWARE / "version.txt").read_text().strip()
    assert whole_image_fault(data) is None
