"""ESP32 app images for the tests: complete and intact by every check the plugin makes
(``image.read_image``, ``image.whole_image_fault``), with the version and project a test asks
for and no build behind them."""
from __future__ import annotations

import hashlib
import struct


def _field(text: str, size: int) -> bytes:
    return text.encode("ascii").ljust(size, b"\0")


def make_app_image(version: str = "0.6.0", project: str = "candidate_fw",
                   payload: int = 4096, seed: int = 1) -> bytes:
    """Image header, a segment holding the app descriptor, a segment of ``payload``
    reproducible bytes, the checksum byte and the appended SHA-256."""
    desc = (struct.pack("<II", 0xABCD5432, 0) + bytes(8) + _field(version, 32)
            + _field(project, 32) + _field("12:00:00", 16) + _field("Dec  6 2026", 16)
            + _field("v6.1.1", 32))
    desc = desc.ljust(256, b"\0")
    data, x = bytearray(), seed
    while len(data) < payload:
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        data.append((x >> 16) & 0xFF)
    segments = [(0x3F400020, desc), (0x40080000, bytes(data))]

    header = bytearray(24)
    header[0] = 0xE9                     # magic
    header[1] = len(segments)
    header[2], header[3] = 0x02, 0x20    # flash mode and speed/size, not checked
    header[4:8] = (0x40080000).to_bytes(4, "little")
    header[12:14] = (0).to_bytes(2, "little")   # chip ESP32
    header[23] = 1                       # SHA-256 appended
    body = bytearray(header)
    checksum = 0xEF
    for addr, seg in segments:
        body += struct.pack("<II", addr, len(seg)) + seg
        for byte in seg:
            checksum ^= byte
    body += bytes(15 - len(body) % 16)   # the checksum byte closes a 16-byte block
    body.append(checksum)
    return bytes(body) + hashlib.sha256(body).digest()
