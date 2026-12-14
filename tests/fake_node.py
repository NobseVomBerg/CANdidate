"""Simulated CANdidate node for the host tests (python-can virtual bus, no python-canopen).

Behaves as documented in docs/object-dictionary.md and docs/milestones/M4-program-download.md:
SDO server with expedited and segmented upload, expedited download and the CiA 301 block download to 0x1F50:01
(python-canopen's own SDO server refuses block downloads, so this one is written directly).
"""

import binascii
import struct
import threading
import time
import zlib

import can

NODE_ID = 0x10
PRODUCT_FW = 0x43440001
PRODUCT_BL = 0x43440002
# Versions of a fresh node (the current release). 0x100A, 0x1018:03 and 0x2000:03 then follow fw_version and
# bl_version; a stored image sets fw_version to its own version, as on the board.
VERSION_FW = "1.0.0"
VERSION_BL = "1.0.0"
SWITCH_DELAY_S = 0.1  # 100 ms between the answer to 0x1F51 and the boot-up
BLKSIZE = 127

ABORT_NO_OBJECT = 0x06020000
ABORT_GENERAL = 0x08000020
ABORT_DEVICE_STATE = 0x08000022  # the real BL returns ODR_DATA_DEV_STATE for 0x1F51 = 1 without a valid FW
ABORT_CRC = 0x05040004
ABORT_BAD_VALUE = 0x06090030
ABORT_COMMAND = 0x05040001
ABORT_TOGGLE = 0x05030000
ABORT_TIMEOUT = 0x05040000
ABORT_TOO_LONG = 0x06070012
ABORT_TOO_SHORT = 0x06070013

JUDGE_BYTES = 896  # the real node judges the image header when its 900-byte buffer is first handed over
SEGMENT_TIMEOUT_S = 1.0


def version_code(text):
    major, minor, patch = (int(part) for part in text.split("."))
    return major << 16 | minor << 8 | patch


def header_ok(data):
    """The header check of bootloader_app/main/bl_image.c on the first 288 bytes (image header, segment header, app
    descriptor): ESP image magic, chip ESP32, app descriptor magic, project name candidate_fw."""
    if len(data) < 288:
        return False
    project = bytes(data[80:112]).split(b"\0", 1)[0]
    return (
        data[0] == 0xE9
        and int.from_bytes(data[12:14], "little") == 0
        and int.from_bytes(data[32:36], "little") == 0xABCD5432
        and project == b"candidate_fw"
    )


class FakeNode:
    def __init__(self, channel, state="fw", node_id=NODE_ID, refuse_image=False, wrong_crc=False, no_bootup=False,
                 end_delay_s=0, fw_version=VERSION_FW, bl_version=VERSION_BL, serial=0x12345678, rollback=False):
        assert state in ("fw", "bl")
        self.channel = channel
        self.state = state
        self.node_id = node_id
        self.refuse_image = refuse_image
        self.wrong_crc = wrong_crc
        self.no_bootup = no_bootup
        self.end_delay_s = end_delay_s  # segmented download: pause before the answer to the last segment
        self.fw_version = fw_version  # of the installed FW; a stored image replaces it with its own version
        self.bl_version = bl_version
        self.serial = serial
        self.rollback = rollback  # a started FW does not confirm itself: the previous FW (or the BL) is back after SWITCH_DELAY_S
        # recorded for the tests
        self.received = b""  # bytes of the last good block download
        self.writes_1f51 = []  # every value written to 0x1F51:01
        self.states = [state]  # states over time, e.g. ["fw", "bl", "fw"]
        self.bootups = 0
        self.sdo_requests = 0  # frames the client sent to the node's SDO server
        # program state of the BL: two FW slots. valid/crc/fw_version describe the FW slot (the FW the BL starts); prev
        # is None or (crc, version) of a valid other slot, the rollback target.
        self.valid = state == "fw"  # a running FW is an installed one
        self.crc = 0
        self.prev = None  # flash_all.py erases the first sector: a fresh node has no valid other slot
        self.flash_status = 0x00 if self.valid else 0x02
        self.error = None  # exception in the thread, if any
        self._bus = None
        self._thread = None
        self._stop = threading.Event()
        self._switch = None  # (time, new state, send boot-up, rollback)
        self._block = None  # running block download
        self._seg = None  # running segmented download
        self._finish = None  # last handover accepted, waiting for end_delay_s: {at, data, reply}
        self._started = False  # the BL has accepted the header: the download goes into the other slot, 0x1F57 was set to busy

    # --- lifecycle -------------------------------------------------------------------------------------------------
    def start(self):
        self._bus = can.Bus(interface="virtual", channel=self.channel, receive_own_messages=False)
        self._thread = threading.Thread(target=self._run, name="fake-node", daemon=True)
        self._thread.start()
        return self

    def stop(self):
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=5)
            assert not self._thread.is_alive(), "fake node thread did not stop"
        if self._bus is not None:
            self._bus.shutdown()
            self._bus = None

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.stop()

    # --- helpers ---------------------------------------------------------------------------------------------------
    def _send(self, cob_id, data):
        # SDO frames have 8 bytes; NMT error control (boot-up, heartbeat) has exactly 1 (CiA 301)
        data = bytes(data) if cob_id == 0x700 + self.node_id else bytes(data).ljust(8, b"\0")[:8]
        self._bus.send(can.Message(arbitration_id=cob_id, data=data, is_extended_id=False))

    def _tx(self, data):
        self._send(0x580 + self.node_id, data)

    def _abort(self, index, sub, code):
        self._tx(b"\x80" + struct.pack("<HBI", index, sub, code))

    def _set_state(self, new_state, bootup):
        self.state = new_state
        self.states.append(new_state)
        if bootup and not self.no_bootup:
            self._send(0x700 + self.node_id, b"\x00")
            self.bootups += 1

    @property
    def _product(self):
        return PRODUCT_FW if self.state == "fw" else PRODUCT_BL

    def _version(self):
        return (self.fw_version if self.state == "fw" else self.bl_version).encode("ascii")

    def _value(self, index, sub):
        """Bytes of a readable object, None if it does not exist."""
        fw = self.state == "fw"
        if (index, sub) == (0x1018, 2):
            return struct.pack("<I", self._product)
        if (index, sub) == (0x1018, 1):
            return struct.pack("<I", 0)
        if (index, sub) == (0x1018, 3):
            return struct.pack("<I", version_code(self.fw_version if fw else self.bl_version))
        if (index, sub) == (0x1018, 4):
            return struct.pack("<I", self.serial)
        if (index, sub) == (0x1008, 0):
            return b"CANdidate FW" if fw else b"CANdidate BL"
        if (index, sub) == (0x2000, 3):
            return struct.pack("<I", version_code(self.fw_version) if fw or self.valid else 0)
        if (index, sub) == (0x2000, 4):
            return bytes([1 if fw else 2])
        if (index, sub) == (0x1F51, 1):
            return bytes([1 if fw else 0])
        if (index, sub) == (0x1F56, 1):
            crc = self.crc ^ 0xFFFFFFFF if self.wrong_crc else self.crc
            return struct.pack("<I", crc)
        if (index, sub) == (0x1F57, 1) and not fw:
            return bytes([self.flash_status])
        if (index, sub) == (0x100A, 0):
            return self._version()
        return None

    # --- thread ----------------------------------------------------------------------------------------------------
    def _run(self):
        self._upload = None  # segmented upload in progress: [data, offset, toggle]
        try:
            while not self._stop.is_set():
                if self._switch is not None and time.monotonic() >= self._switch[0]:
                    _, new_state, bootup, rolled_back = self._switch
                    self._switch = None
                    if rolled_back and self.prev is not None:
                        # the IDF bootloader found the new FW not confirmed: the previous FW runs again, the
                        # rolled-back image becomes the other slot
                        bad_crc = self.crc
                        (self.crc, self.fw_version), self.prev = self.prev, (self.crc, self.fw_version)
                        self.valid = True
                        self._set_state("fw", bootup)
                        # the FW reports and resets back to back before the stack sends either: register byte 0x00 in both
                        self._send(0x80 + self.node_id, struct.pack("<HBBI", 0x6200, 0x00, 0x41, bad_crc))
                        self._send(0x80 + self.node_id, struct.pack("<HBBI", 0x0000, 0x00, 0x41, bad_crc))
                        continue
                    if rolled_back:  # no previous FW: back in the BL, the FW slot is invalid
                        self.valid = False
                        self.flash_status = 0x02
                    self._set_state(new_state, bootup)
                self._tick()
                msg = self._bus.recv(timeout=0.01)
                if msg is None or msg.is_remote_frame:
                    continue
                if msg.arbitration_id == 0x600 + self.node_id:
                    self.sdo_requests += 1
                    self._on_sdo(bytes(msg.data))
        except Exception as e:  # noqa: BLE001 - reported to the test through .error
            self.error = e

    def _on_sdo(self, d):
        cmd = d[0] >> 5
        if self._finish is not None and cmd == 0:
            return  # the last handover is being checked; segments are not looked at
        if self._block is not None and self._block["phase"] == "data":
            if d[0] == 0x80:  # client abort (sequence number 0 is no segment): no answer
                self._end_stream()
                return
            self._on_block_segment(d)
            return
        if cmd == 0 and self._seg is not None:
            self._on_seg_segment(d)
            return
        if cmd == 4:
            self._end_stream()  # client abort
        if self._block is not None and self._block["phase"] == "end":
            if d[0] & 0xC3 == 0xC1:
                self._on_block_end(d)
                return
            self._end_stream()
        if cmd == 1:  # initiate download (expedited only is used here)
            self._on_download_initiate(d)
        elif cmd == 6:  # block download initiate
            if d[0] & 0x01:
                self._abort(0, 0, ABORT_COMMAND)
            else:
                self._end_stream()
                self._on_block_initiate(d)
        elif cmd == 2:  # initiate upload
            index, sub = struct.unpack_from("<HB", d, 1)
            self._on_upload_initiate(index, sub)
        elif cmd == 3:  # upload segment
            self._on_upload_segment(d)
        elif cmd == 4:  # client abort
            self._upload = None
        else:
            self._abort(0, 0, ABORT_COMMAND)

    # --- upload ----------------------------------------------------------------------------------------------------
    def _on_upload_initiate(self, index, sub):
        value = self._value(index, sub)
        if value is None:
            self._abort(index, sub, ABORT_NO_OBJECT)
            return
        if len(value) <= 4:
            self._tx(bytes([0x43 | ((4 - len(value)) << 2)]) + struct.pack("<HB", index, sub) + value)
        else:
            self._upload = [value, 0, 0, index, sub]
            self._tx(bytes([0x41]) + struct.pack("<HBI", index, sub, len(value)))

    def _on_upload_segment(self, d):
        if self._upload is None:
            self._abort(0, 0, ABORT_COMMAND)
            return
        value, offset, toggle, index, sub = self._upload
        if ((d[0] >> 4) & 1) != toggle:
            self._upload = None
            self._abort(index, sub, 0x05030000)
            return
        chunk = value[offset : offset + 7]
        offset += len(chunk)
        last = offset >= len(value)
        self._tx(bytes([(toggle << 4) | ((7 - len(chunk)) << 1) | int(last)]) + chunk)
        self._upload = None if last else [value, offset, toggle ^ 1, index, sub]

    # --- expedited download ----------------------------------------------------------------------------------------
    def _on_download_initiate(self, d):
        index, sub = struct.unpack_from("<HB", d, 1)
        if not (d[0] & 0x02):
            self._on_seg_initiate(d)
            return
        self._end_stream()  # a new request drops an open stream
        n = (4 - ((d[0] >> 2) & 3)) if d[0] & 0x01 else 4
        value = d[4 : 4 + n]
        if (index, sub) != (0x1F51, 1):
            self._abort(index, sub, ABORT_NO_OBJECT)
            return
        v = value[0] if value else 0
        self.writes_1f51.append(v)
        if self.state == "fw":
            if v != 0:
                self._abort(index, sub, ABORT_BAD_VALUE)
                return
            self._tx(b"\x60" + struct.pack("<HB", index, sub))
            self._switch = (time.monotonic() + SWITCH_DELAY_S, "bl", True, False)
        else:
            if v == 1:
                if not self.valid:
                    self._abort(index, sub, ABORT_DEVICE_STATE)
                    return
                self._tx(b"\x60" + struct.pack("<HB", index, sub))
                if self.rollback:
                    self._switch = (time.monotonic() + SWITCH_DELAY_S, "bl", True, True)
                else:
                    self._switch = (time.monotonic() + SWITCH_DELAY_S, "fw", True, False)
            elif v == 0:
                self._tx(b"\x60" + struct.pack("<HB", index, sub))
            else:
                self._abort(index, sub, ABORT_BAD_VALUE)

    # --- flash status and stream handling, shared by the segmented and the block server -----------------------------
    # Follows bootloader_app/main/bl_download.c: the BL touches nothing before it has accepted the image header; then
    # the download goes into the other slot (what it held is gone, prev = None), the FW slot stays valid, and
    # 0x1F57 = 0x01 (busy). The SDO server checks the announced
    # size and the block CRC before the last chunk is handed to the BL (validateAndWriteToOD in CO_SDOserver.c).
    def _end_stream(self):
        """The stream ends without the BL seeing its last chunk (abort, timeout, error, new initiate)."""
        self._seg = None
        self._block = None
        self._finish = None
        if self._started:
            self._started = False
            self.flash_status = 0x02

    def _judge(self, index, sub, data):
        """The first handover to the BL, with the bytes it gets. False: the header is refused (abort sent, the installed
        FW slot is untouched)."""
        if self.refuse_image or not header_ok(data):
            self.flash_status = 0x06
            self._abort(index, sub, ABORT_GENERAL)
            self._seg = None
            self._block = None
            return False
        self.prev = None
        self.flash_status = 0x01
        self._started = True
        return True

    def _size_error(self, got, size):
        if size is not None and got != size:
            return ABORT_TOO_LONG if got > size else ABORT_TOO_SHORT
        return None

    def _complete(self, data, reply):
        """Last handover with an accepted header: wait end_delay_s, store, then answer."""
        self._seg = None
        self._block = None
        self._finish = {"at": time.monotonic() + self.end_delay_s, "data": data, "reply": reply}
        self._tick()

    def _store(self, data):
        self.received = data
        if self.valid:  # the previous FW slot becomes the other slot, the rollback target
            self.prev = (self.crc, self.fw_version)
        self.valid = True
        version = bytes(data[48:80]).split(b"\0", 1)[0].decode("ascii", "replace")  # app descriptor: version
        if len(version.split(".")) == 3 and all(p.isdigit() for p in version.split(".")):
            self.fw_version = version
        self.crc = zlib.crc32(data) & 0xFFFFFFFF
        self.flash_status = 0x00
        self._started = False

    def _tick(self):
        now = time.monotonic()
        s = self._seg
        if s is not None and now - s["last_rx"] > SEGMENT_TIMEOUT_S:
            self._abort(s["index"], s["sub"], ABORT_TIMEOUT)
            self._end_stream()
        f = self._finish
        if f is not None and now >= f["at"]:
            self._finish = None
            self._store(f["data"])
            self._tx(f["reply"])

    # --- segmented download ----------------------------------------------------------------------------------------
    def _on_seg_initiate(self, d):
        index, sub = struct.unpack_from("<HB", d, 1)
        self._end_stream()  # a new initiate drops any open stream; the node itself is not changed
        if (index, sub) != (0x1F50, 1) or self.state != "bl":
            self._abort(index, sub, ABORT_NO_OBJECT)
            return
        size = struct.unpack_from("<I", d, 4)[0] if d[0] & 0x01 else None
        self._seg = {"data": bytearray(), "index": index, "sub": sub, "size": size, "toggle": 0, "judged": False,
                     "last_rx": time.monotonic()}
        self._tx(b"\x60" + struct.pack("<HB", index, sub))

    def _on_seg_segment(self, d):
        s = self._seg
        s["last_rx"] = time.monotonic()
        if ((d[0] >> 4) & 1) != s["toggle"]:
            self._abort(s["index"], s["sub"], ABORT_TOGGLE)
            self._end_stream()
            return
        last = bool(d[0] & 1)
        s["data"] += d[1 : 8 - ((d[0] >> 1) & 7)]
        reply = bytes([0x20 | (s["toggle"] << 4)])
        if last:
            err = self._size_error(len(s["data"]), s["size"])
            if err is not None:
                self._abort(s["index"], s["sub"], err)
                self._end_stream()
                return
        # first handover to the BL: when the 900-byte buffer is full (896 bytes), or at the last segment
        if not s["judged"] and (len(s["data"]) >= JUDGE_BYTES or last):
            s["judged"] = True
            if not self._judge(s["index"], s["sub"], s["data"]):
                return
        if last:
            self._complete(bytes(s["data"]), reply)
            return
        self._tx(reply)
        s["toggle"] ^= 1

    # --- block download (CiA 301) ----------------------------------------------------------------------------------
    def _on_block_initiate(self, d):
        index, sub = struct.unpack_from("<HB", d, 1)
        self._end_stream()  # a new initiate drops any open stream; the node itself is not changed
        if (index, sub) != (0x1F50, 1) or self.state != "bl":
            self._abort(index, sub, ABORT_NO_OBJECT)
            return
        size = struct.unpack_from("<I", d, 4)[0] if d[0] & 0x02 else None
        self._block = {
            "phase": "data",
            "data": bytearray(),
            "index": index,
            "sub": sub,
            "size": size,
            "crc_supported": bool(d[0] & 0x04),
            "expect": 1,
            "ackseq": 0,
            "subblocks": 0,
            "judged": False,
        }
        self._tx(bytes([0xA4]) + struct.pack("<HBB", index, sub, BLKSIZE))

    def _on_block_segment(self, d):
        b = self._block
        seq = d[0] & 0x7F
        last = bool(d[0] & 0x80)
        if seq == b["expect"]:
            b["data"] += d[1:8]
            b["ackseq"] = seq
            b["expect"] += 1
            b["last_ok"] = last
        # out of sequence: dropped, the acknowledge reports the last good sequence number
        if last or seq == BLKSIZE:
            # the buffer is handed to the BL between sub-blocks; the last sub-block is handled at the block end
            if not b.get("last_ok") and not b["judged"] and b["ackseq"] == BLKSIZE:
                b["judged"] = True
                if not self._judge(b["index"], b["sub"], b["data"]):
                    return
            b["subblocks"] += 1
            self._tx(bytes([0xA2, b["ackseq"], BLKSIZE]))
            b["expect"] = 1
            b["ackseq"] = 0
            if b.get("last_ok"):
                b["phase"] = "end"

    def _on_block_end(self, d):
        b = self._block
        unused = (d[0] >> 2) & 7
        crc16 = struct.unpack_from("<H", d, 1)[0]
        data = bytes(b["data"][: len(b["data"]) - unused])
        err = self._size_error(len(data), b["size"])
        if err is None and b["crc_supported"] and binascii.crc_hqx(data, 0) != crc16:
            err = ABORT_CRC
        if err is not None:
            self._abort(b["index"], b["sub"], err)
            self._end_stream()
            return
        if not b["judged"] and not self._judge(b["index"], b["sub"], data):
            return
        self._complete(data, b"\xA1" + b"\0" * 7)
