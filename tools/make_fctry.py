#!/usr/bin/env python3
"""Build the factory data image (partition fctry, NVS namespace fct) with the IDF NVS partition generator.

    python tools/make_fctry.py --hw-variant 7 --serial 0xC0FFEE01 [-o build/fctry.bin]

Keys: hw_variant (u16), serial (u32). A value that is left out is not written, so its default applies.
Flash the image with: python tools/flash_all.py --port <p> --fctry build/fctry.bin
Needs IDF_PATH (activated ESP-IDF environment).
"""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PARTITION_SIZE = 0x6000


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--hw-variant", type=lambda s: int(s, 0), help="hardware variant, 0..65535")
    ap.add_argument("--serial", type=lambda s: int(s, 0), help="serial number, 0..0xFFFFFFFF")
    ap.add_argument("-o", "--output", default=str(REPO / "build" / "fctry.bin"))
    args = ap.parse_args()

    if args.hw_variant is None and args.serial is None:
        ap.error("give at least one of --hw-variant and --serial")
    if args.hw_variant is not None and not 0 <= args.hw_variant <= 0xFFFF:
        ap.error("--hw-variant must be in 0..65535")
    if args.serial is not None and not 0 <= args.serial <= 0xFFFFFFFF:
        ap.error("--serial must be in 0..0xFFFFFFFF")

    idf = os.environ.get("IDF_PATH")
    if not idf:
        print("IDF_PATH is not set: run this in the activated ESP-IDF environment", file=sys.stderr)
        return 1
    generator = Path(idf) / "components" / "nvs_flash" / "nvs_partition_generator" / "nvs_partition_gen.py"
    if not generator.is_file():
        print(f"not found: {generator}", file=sys.stderr)
        return 1

    out = Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    rows = ["key,type,encoding,value", "fct,namespace,,"]
    if args.hw_variant is not None:
        rows.append(f"hw_variant,data,u16,{args.hw_variant}")
    if args.serial is not None:
        rows.append(f"serial,data,u32,{args.serial}")

    with tempfile.TemporaryDirectory() as tmp:
        csv_path = Path(tmp) / "fctry.csv"
        csv_path.write_text("\n".join(rows) + "\n", encoding="utf-8")
        cmd = [sys.executable, str(generator), "generate", str(csv_path), str(out), hex(PARTITION_SIZE)]
        result = subprocess.run(cmd)
    if result.returncode != 0:
        print("nvs_partition_gen.py failed", file=sys.stderr)
        return 1
    print(f"{out}: {out.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
