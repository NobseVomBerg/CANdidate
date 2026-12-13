"""What an ESP-IDF app image says about itself, read the way the CANdidate bootloader reads it.

Before it writes anything, the bootloader checks the first ``HEAD_SIZE`` bytes
(``bootloader_app/main/bl_image.c``): image header magic, chip ESP32, app descriptor magic and
the project name ``candidate_fw``. The rest of the file is not looked at until the end of the
transfer, where ``esp_ota_end`` checks the whole image.
"""
from __future__ import annotations

import hashlib
import zlib
from dataclasses import dataclass

IMAGE_MAGIC = 0xE9
CHIP_ESP32 = 0x0000
DESC_MAGIC = 0xABCD5432
#: esp_image_header_t (24 bytes) and the first esp_image_segment_header_t (8 bytes)
DESC_OFFSET = 24 + 8
#: header, first segment header and esp_app_desc_t: BL_IMAGE_HEAD_SIZE in bl_image.h
HEAD_SIZE = DESC_OFFSET + 256
FW_PROJECT = "candidate_fw"
BL_PROJECT = "candidate_bl"
#: one FW slot, ota_0 or ota_1 (partitions.csv, both the same size); a larger image fails
#: once the write reaches the end of the slot
MAX_SIZE = 0x180000


@dataclass(frozen=True)
class AppImage:
    project: str  # app descriptor project_name
    version: str  # app descriptor version, "0.5.0" (from version.txt)
    built: str    # build date and time, "Dec  6 2026 05:31:19"
    idf: str      # ESP-IDF version the app was built with
    size: int
    crc32: int    # zlib.crc32 of the whole file: what 0x1F56:01 answers after the download


def _text(data: bytes, offset: int, size: int) -> str:
    return data[offset:offset + size].split(b"\0", 1)[0].decode("ascii", "replace")


def read_image(data: bytes) -> AppImage | None:
    """The app descriptor of an ESP32 app image, or None for anything else."""
    if len(data) < HEAD_SIZE or data[0] != IMAGE_MAGIC:
        return None
    if int.from_bytes(data[12:14], "little") != CHIP_ESP32:
        return None
    d = DESC_OFFSET
    if int.from_bytes(data[d:d + 4], "little") != DESC_MAGIC:
        return None
    return AppImage(project=_text(data, d + 48, 32), version=_text(data, d + 16, 32),
                    built=f"{_text(data, d + 96, 16)} {_text(data, d + 80, 16)}",
                    idf=_text(data, d + 112, 32), size=len(data), crc32=zlib.crc32(data))


def whole_image_fault(data: bytes) -> str | None:
    """What the check of the whole image at the end of the transfer (``esp_ota_end``) would
    object to, or None for a complete, intact image: the length the segment headers add up
    to, the checksum byte over the segment data and the appended SHA-256. Used where no
    bootloader does the check, in the demo simulation."""
    if read_image(data) is None:
        return "no ESP32 app image"
    count, hashed = data[1], data[23]
    offset, checksum = 24, 0xEF
    for _ in range(count):
        size = int.from_bytes(data[offset + 4:offset + 8], "little")
        for byte in data[offset + 8:offset + 8 + size]:
            checksum ^= byte
        offset += 8 + size
    end = (offset | 15) + 1  # the checksum byte closes a 16-byte block
    if len(data) != end + (32 if hashed else 0):
        return f"{len(data)} bytes, the segments add up to {end + (32 if hashed else 0)}"
    if data[end - 1] != checksum:
        return "checksum mismatch"
    if hashed and hashlib.sha256(data[:end]).digest() != data[end:end + 32]:
        return "SHA-256 mismatch"
    return None


def with_project(data: bytes, project: str) -> bytes:
    """The same image under another project name: what a firmware for another device looks
    like to the bootloader's header check. For the negative tests."""
    raw = project.encode("ascii")
    if len(raw) >= 32:
        raise ValueError(f"project name {project!r} does not fit the app descriptor")
    at = DESC_OFFSET + 48
    return data[:at] + raw.ljust(32, b"\0") + data[at + 32:]


def version_code(text: str) -> int:
    """"0.5.0" as 0x1018:03 and 0x2000:02/03 carry it: major << 16 | minor << 8 | patch."""
    major, minor, patch = (int(part) for part in text.split("."))
    return major << 16 | minor << 8 | patch


def version_text(code: int) -> str:
    """The reverse of ``version_code``."""
    return f"{code >> 16 & 0xFF}.{code >> 8 & 0xFF}.{code & 0xFF}"
