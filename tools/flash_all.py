"""Build and flash both apps (bootloader app and firmware) to one board.

Usage: python tools/flash_all.py --port COM9 [--selftest | --setup <name>] [--boot fw|bl] [--no-build] [--erase]
       [--fctry <file>]

Flash layout (partitions.csv): IDF bootloader 0x1000, partition table 0x8000, bootloader app (factory) 0x10000,
firmware (ota_0) 0x90000; the first sector of the second FW slot (ota_1, 0x210000) is erased, so no older FW there
stays startable. With --selftest a second copy of the firmware image goes to 0x3A0000 (not in the partition table),
the source of the self-test download. --fctry <file> (from tools/make_fctry.py) writes the factory data to fctry
0x390000 (max 0x6000 bytes); without it the partition is left alone, --erase empties it. Afterwards otadata is erased,
so the board starts in the bootloader app; with --boot fw (default) ota_0 is selected, so it starts the firmware.
Run it in the activated ESP-IDF environment.
--selftest builds and flashes the self-test variants (build_selftest) of both apps.
--setup <name> builds and flashes the FW of setups/<name>.defaults (firmware/build_<name>) with the normal BL; a
setup is FW only (docs/modules/README.md) and does not go together with --selftest.
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
IDF_PATH = Path(os.environ.get("IDF_PATH", ""))
OTADATA = (0xD000, 0x2000)
FW_OFFSET = 0x90000
FW1_OFFSET = 0x210000  # ota_1: its first sector is erased
SOURCE_OFFSET = 0x3A0000  # behind the last partition: copy of the FW image, source of the self-test download
SOURCE_MAX = 0x60000
FCTRY_OFFSET = 0x390000
FCTRY_MAX = 0x6000


def run(cmd, cwd=None):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], cwd=cwd, check=True)


def build_dir(app: str, selftest: bool, setup: str = "") -> Path:
    """build, build_selftest, or build_<setup> for the FW of a setup; the BL never takes a setup."""
    if setup and app == "firmware":
        return ROOT / app / f"build_{setup}"
    return ROOT / app / ("build_selftest" if selftest else "build")


def build_cmd(app: str, board: str, selftest: bool, setup: str = "") -> list:
    cmd = [sys.executable, IDF_PATH / "tools" / "idf.py", "-D", f"BOARD={board}"]
    if selftest:
        cmd += ["-B", "build_selftest", "-D", "SDKCONFIG=build_selftest/sdkconfig", "-D", "CANDIDATE_SELFTEST=1"]
    elif setup and app == "firmware":
        cmd += ["-B", f"build_{setup}", "-D", f"SDKCONFIG=build_{setup}/sdkconfig", "-D", f"SETUP={setup}"]
    return cmd + ["build"]


def build(app: str, board: str, selftest: bool, setup: str = "") -> None:
    run(build_cmd(app, board, selftest, setup), cwd=ROOT / app)


def flasher_args(app: str, selftest: bool, setup: str = "") -> dict:
    with open(build_dir(app, selftest, setup) / "flasher_args.json", encoding="utf-8") as f:
        return json.load(f)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", required=True)
    ap.add_argument("--board", default="d1mini32")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--setup", default="", help="FW of setups/<name>.defaults, built in firmware/build_<name>")
    ap.add_argument("--boot", choices=["fw", "bl"], default="fw")
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--erase", action="store_true", help="erase the whole flash first (also NVS)")
    ap.add_argument("--fctry", type=Path, help="factory data image from tools/make_fctry.py, written to 0x390000")
    ap.add_argument("--baud", default="460800")
    args = ap.parse_args()

    if not IDF_PATH.is_dir():
        print("IDF_PATH is not set: run this in the activated ESP-IDF environment", file=sys.stderr)
        return 1

    if args.setup:
        if args.selftest:
            print("--setup and --selftest do not go together: the self test runs the reference build", file=sys.stderr)
            return 1
        if not (ROOT / "setups" / f"{args.setup}.defaults").is_file():
            print(f"setups/{args.setup}.defaults does not exist", file=sys.stderr)
            return 1

    if args.fctry is not None:
        if not args.fctry.is_file():
            print(f"{args.fctry}: no such file", file=sys.stderr)
            return 1
        if args.fctry.stat().st_size > FCTRY_MAX:
            print(f"{args.fctry} is larger than the fctry partition (0x{FCTRY_MAX:x} bytes)", file=sys.stderr)
            return 1

    if not args.no_build:
        build("bootloader_app", args.board, args.selftest)
        build("firmware", args.board, args.selftest, args.setup)

    bl_dir = build_dir("bootloader_app", args.selftest)
    fw_dir = build_dir("firmware", args.selftest, args.setup)
    bl_args = flasher_args("bootloader_app", args.selftest)
    fw_args = flasher_args("firmware", args.selftest, args.setup)

    settings = bl_args["flash_settings"]
    files = {int(off, 16): bl_dir / name for off, name in bl_args["flash_files"].items()}
    files[FW_OFFSET] = fw_dir / fw_args["app"]["file"]
    if args.selftest:
        if files[FW_OFFSET].stat().st_size > SOURCE_MAX:
            print("the FW image is larger than the source area of the download test", file=sys.stderr)
            return 1
        files[SOURCE_OFFSET] = files[FW_OFFSET]
    if args.fctry is not None:
        files[FCTRY_OFFSET] = args.fctry.resolve()
    for off, path in sorted(files.items()):
        print(f"  0x{off:05x} {path.relative_to(ROOT) if path.is_relative_to(ROOT) else path}")

    esptool = [sys.executable, "-m", "esptool", "--chip", bl_args["extra_esptool_args"]["chip"], "-p", args.port,
               "-b", args.baud]
    if args.erase:
        run(esptool + ["erase-flash"])
    write = ["write-flash", "--flash-mode", settings["flash_mode"], "--flash-freq", settings["flash_freq"],
             "--flash-size", settings["flash_size"]]
    for off, path in sorted(files.items()):
        write += [f"0x{off:x}", path]
    run(esptool + write)
    run(esptool + ["erase-region", f"0x{FW1_OFFSET:x}", "0x1000"])
    run(esptool + ["erase-region", f"0x{OTADATA[0]:x}", f"0x{OTADATA[1]:x}"])

    if args.boot == "fw":
        otatool = IDF_PATH / "components" / "app_update" / "otatool.py"
        run([sys.executable, otatool, "--port", args.port, "--partition-table-file",
             bl_dir / "partition_table" / "partition-table.bin", "--partition-table-offset", "0x8000",
             "switch_ota_partition", "--name", "ota_0"])
    print(f"done: the board starts the {'firmware' if args.boot == 'fw' else 'bootloader app'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
