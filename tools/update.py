"""Reference update of a CANdidate node over CAN (CiA 302-3 program download, docs/milestones/M4-program-download.md).

The sequence lives in bench/plugin/cob_candidate/download.py and is shared with the CANopen Bench plugin;
this script only supplies the python-canopen link to the node. Tested against a simulated node
(tests/test_update.py) and on a real bus (IXXAT USB-to-CAN V2, 500 kbit/s).

Usage:
    python tools/update.py --interface ixxat --channel 0 --bitrate 500 --node 0x10 firmware/build/candidate_fw.bin

Steps (see download.py):
 1. 0x1018:02 tells what runs. If it is the FW: write 0x1F51 = 0 and wait for the bootloader.
 2. Block download of the file to 0x1F50:01, its size announced.
 3. 0x1F57 must be 0 (valid program), 0x1F56 must equal the CRC-32 of the file.
 4. Write 0x1F51 = 1 (start), wait for the FW, print 0x100A.
--no-start stops after step 3. Exit code 0 only if every step succeeded.
The file is checked before the bus is touched: it must be an ESP32 app image of the project candidate_fw.
Needs: pip install -r tools/requirements.txt
"""

import argparse
import contextlib
import io
import logging
import sys
import time
import zlib
from pathlib import Path

import canopen

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "bench" / "plugin"))

from cob_candidate.download import Aborted, NoAnswer, Stopped, UpdateFailed  # noqa: E402
from cob_candidate.download import update as run_sequence  # noqa: E402
from cob_candidate.image import FW_PROJECT, MAX_SIZE, read_image  # noqa: E402

BOOTUP_TIMEOUT_S = 10.0
END_TIMEOUT_S = 10.0  # esp_ota_end checks the whole image before it answers the end of the block transfer
SDO_TIMEOUT_S = 1.0
PIECE = 4096


def _chain(exc):
    """exc and everything it was raised from, outermost first."""
    chain = []
    while exc is not None and exc not in chain:
        chain.append(exc)
        exc = exc.__context__
    return chain


@contextlib.contextmanager
def _mapped():
    """python-canopen's exceptions as the ones of the shared sequence.

    python-canopen's close() of a stream can replace the real abort by 0x05040001 (it keeps the real one as
    __context__), so the abort code is the innermost SdoAbortedError of the chain."""
    try:
        yield
    except (Aborted, NoAnswer, Stopped):
        raise
    except (canopen.SdoAbortedError, canopen.SdoCommunicationError, TimeoutError) as exc:
        chain = _chain(exc)
        for e in reversed(chain):
            if isinstance(e, Stopped):
                raise e from None
            if isinstance(e, canopen.SdoAbortedError):
                raise Aborted(e.code) from exc
        raise NoAnswer(str(exc)) from exc


class CanopenLink:
    """The Link of cob_candidate.download over a python-canopen RemoteNode."""

    def __init__(self, network, node_id):
        self._sdo = network.add_node(node_id).sdo  # no object dictionary: only raw SDO access by index
        self._sdo.RESPONSE_TIMEOUT = SDO_TIMEOUT_S

    def read_int(self, index, sub):
        with _mapped():
            return int.from_bytes(self._sdo.upload(index, sub), "little")

    def read_text(self, index, sub):
        with _mapped():
            return self._sdo.upload(index, sub).decode("ascii", errors="replace").split("\0", 1)[0]

    def write_u8(self, index, sub, value):
        with _mapped():
            self._sdo.download(index, sub, bytes([value]))

    def download(self, index, sub, data, progress, timeout):
        sdo = self._sdo
        previous = sdo.RESPONSE_TIMEOUT
        sdo.RESPONSE_TIMEOUT = timeout  # the answer to the end of the transfer comes after the image check
        try:
            with _mapped():
                # buffering=0: the raw block stream takes 7 bytes per write; io.BufferedWriter fails with
                # BlockingIOError when a piece does not end on a multiple of 7
                with sdo.open(index, sub, "wb", buffering=0, size=len(data), block_transfer=True) as stream:
                    pending = b""
                    for start in range(0, len(data), PIECE):
                        end = min(start + PIECE, len(data))
                        pending += data[start:end]
                        usable = len(pending) if end == len(data) else len(pending) // 7 * 7
                        for at in range(0, usable, 7):
                            stream.write(pending[at : min(at + 7, usable)])
                        pending = pending[usable:]
                        if not progress(end, len(data)):
                            sdo.abort(0x08000000)
                            io.RawIOBase.close(stream)  # closed without the end request that close() would send
                            raise Stopped()
        finally:
            sdo.RESPONSE_TIMEOUT = previous

    def sleep(self, seconds):
        time.sleep(seconds)


class Progress:
    """Prints the download at every further 10 %."""

    def __init__(self):
        self.shown = 0

    def __call__(self, sent, total):
        percent = sent * 100 // total
        if percent >= self.shown + 10 or (percent == 100 and self.shown < 100):
            self.shown = percent // 10 * 10
            print(f"  {self.shown} %  ({sent} of {total} bytes)")
        return True


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", type=Path, help="candidate_fw.bin")
    ap.add_argument("--interface", default="socketcan", help="python-can interface, e.g. ixxat, pcan, socketcan")
    ap.add_argument("--channel", default="0", help="python-can channel")
    ap.add_argument("--bitrate", type=int, default=500, help="kbit/s")
    ap.add_argument("--node", type=lambda s: int(s, 0), default=0x10, help="node-ID")
    ap.add_argument("--no-start", action="store_true", help="stop after the download and the checks")
    args = ap.parse_args()

    try:
        data = args.image.read_bytes()
    except OSError as e:
        print(f"{args.image}: {e}", file=sys.stderr)
        return 1
    info = read_image(data)
    if info is None:
        print(f"{args.image} is not an ESP32 app image", file=sys.stderr)
        return 1
    if info.project != FW_PROJECT:
        print(f"{args.image} is the project {info.project!r}, not {FW_PROJECT!r}", file=sys.stderr)
        return 1
    if len(data) > MAX_SIZE:
        print(f"{args.image} has {len(data)} bytes, the program partition holds {MAX_SIZE}", file=sys.stderr)
        return 1
    print(f"{info.project} {info.version}, {len(data)} bytes, CRC-32 0x{zlib.crc32(data):08x}")

    # python-canopen logs each SDO request that gets no answer as an error. While the node
    # restarts, the polls of 0x1018:02 get none on purpose (download.wait_for); a real failure
    # still arrives here as an exception and is printed below.
    logging.getLogger("canopen.sdo.client").setLevel(logging.CRITICAL)
    network = canopen.Network()
    channel = int(args.channel) if args.channel.isdigit() else args.channel
    network.connect(interface=args.interface, channel=channel, bitrate=args.bitrate * 1000)
    try:
        link = CanopenLink(network, args.node)
        outcome = run_sequence(
            link,
            data,
            start=not args.no_start,
            phase=print,
            progress=Progress(),
            bootup_timeout=BOOTUP_TIMEOUT_S,
            end_timeout=END_TIMEOUT_S,
        )
        if args.no_start:
            print("valid program, the node waits in its bootloader")
        else:
            print(f"firmware {outcome.version} runs")
        return 0
    except UpdateFailed as e:
        print(f"failed at {e.step}: {e.reason}", file=sys.stderr)
        return 1
    except Stopped:
        print("stopped", file=sys.stderr)
        return 1
    finally:
        network.disconnect()


if __name__ == "__main__":
    sys.exit(main())
