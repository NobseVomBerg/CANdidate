"""Reference update of a CANdidate node over CAN (CiA 302-3 program download, docs/milestones/M4-program-download.md).

NOT RUN YET: written against the python-canopen and python-can API without having them installed or a bus to test on
(M4 had no transceiver). The first run on a real bus is the open acceptance item of M4.

Usage:
    python tools/update.py --interface ixxat --channel 0 --bitrate 500 --node 0x10 firmware/build/candidate_fw.bin

Steps:
 1. 0x1018:02 tells what runs. If it is the FW: write 0x1F51 = 0 and wait for the boot-up of the BL.
 2. Check that the BL runs. Block download of the file to 0x1F50:01.
 3. 0x1F57 must be 0 (valid program), 0x1F56 must equal the CRC-32 of the file.
 4. Write 0x1F51 = 1 (start), wait for the boot-up, check that the FW runs, print 0x100A.
--no-start stops after step 3. Exit code 0 only if every step succeeded.
Needs: pip install -r tools/requirements.txt
"""

import argparse
import sys
import zlib
from pathlib import Path

import canopen

PRODUCT_FW = 0x43440001
PRODUCT_BL = 0x43440002
BOOTUP_TIMEOUT_S = 10.0
END_TIMEOUT_S = 10.0  # esp_ota_end checks the whole image before it answers the end of the block transfer


def read_u32(node, index, sub):
    return int.from_bytes(node.sdo.upload(index, sub), "little")


def read_text(node, index, sub=0):
    return node.sdo.upload(index, sub).decode("ascii", errors="replace").rstrip("\0")


def write_u8(node, index, sub, value):
    node.sdo.download(index, sub, bytes([value]))


def wait_bootup(node):
    node.nmt.wait_for_bootup(BOOTUP_TIMEOUT_S)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", type=Path, help="candidate_fw.bin")
    ap.add_argument("--interface", default="socketcan", help="python-can interface, e.g. ixxat, pcan, socketcan")
    ap.add_argument("--channel", default="0", help="python-can channel")
    ap.add_argument("--bitrate", type=int, default=500, help="kbit/s")
    ap.add_argument("--node", type=lambda s: int(s, 0), default=0x10, help="node-ID")
    ap.add_argument("--no-start", action="store_true", help="stop after the download and the checks")
    args = ap.parse_args()

    data = args.image.read_bytes()
    crc = zlib.crc32(data)
    print(f"{args.image}: {len(data)} bytes, CRC-32 0x{crc:08x}")

    network = canopen.Network()
    channel = int(args.channel) if args.channel.isdigit() else args.channel
    network.connect(interface=args.interface, channel=channel, bitrate=args.bitrate * 1000)
    try:
        node = network.add_node(args.node)  # no object dictionary: only raw SDO access by index
        node.sdo.RESPONSE_TIMEOUT = END_TIMEOUT_S

        product = read_u32(node, 0x1018, 2)
        if product == PRODUCT_FW:
            print("firmware runs, 0x1F51 = 0: back to the bootloader")
            write_u8(node, 0x1F51, 1, 0)
            wait_bootup(node)
            product = read_u32(node, 0x1018, 2)
        if product != PRODUCT_BL:
            print(f"unexpected product code 0x{product:08x}", file=sys.stderr)
            return 1
        print(f"bootloader {read_text(node, 0x100A)} runs")

        print("block download to 0x1F50:01")
        with node.sdo.open(0x1F50, 1, "wb", size=len(data), block_transfer=True) as stream:
            stream.write(data)

        status = read_u32(node, 0x1F57, 1)
        node_crc = read_u32(node, 0x1F56, 1)
        print(f"0x1F57 = 0x{status:02x}, 0x1F56 = 0x{node_crc:08x}")
        if status != 0 or node_crc != crc:
            print("the node does not report a valid program with the CRC of the file", file=sys.stderr)
            return 1
        if args.no_start:
            return 0

        write_u8(node, 0x1F51, 1, 1)
        wait_bootup(node)
        product = read_u32(node, 0x1018, 2)
        if product != PRODUCT_FW:
            print(f"the firmware did not start (product code 0x{product:08x})", file=sys.stderr)
            return 1
        print(f"firmware {read_text(node, 0x100A)} runs")
        return 0
    except canopen.SdoAbortedError as e:
        print(f"SDO abort: {e}", file=sys.stderr)
        return 1
    except (canopen.SdoCommunicationError, TimeoutError) as e:
        print(f"no answer from the node: {e}", file=sys.stderr)
        return 1
    finally:
        network.disconnect()


if __name__ == "__main__":
    sys.exit(main())
