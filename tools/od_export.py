#!/usr/bin/env python3
"""Generate OD.c, OD.h and the EDS of an app from its .xdd with the CANopenEditor CLI.

    python tools/od_export.py firmware

For every <app>/od/*.xdd this writes OD.c and OD.h next to the .xdd and
bench/eds/<name>.eds. The CLI path comes from the environment variable
CANOPENEDITOR_CLI (fallback: C:\\Programs\\CANopenEditor\\net481\\EDSSharp.exe).
"""

import os
import platform
import subprocess
import sys
from pathlib import Path

DEFAULT_CLI = r"C:\Programs\CANopenEditor\net481\EDSSharp.exe"
REPO = Path(__file__).resolve().parent.parent


def run_cli(cli, infile, outfile, out_type):
    cmd = [cli, "--infile", str(infile), "--outfile", str(outfile), "--type", out_type]
    if platform.system() != "Windows":
        cmd.insert(0, "mono")
    result = subprocess.run(cmd, capture_output=True, text=True)
    output = (result.stdout + result.stderr).strip()
    if result.returncode != 0 or "rror" in output or "xception" in output:
        sys.exit(f"{' '.join(cmd)} failed ({result.returncode}):\n{output}")
    if not outfile.exists():
        sys.exit(f"{outfile} was not written:\n{output}")


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: od_export.py <app folder, e.g. firmware>")
    app = (REPO / sys.argv[1]).resolve()
    xdds = sorted((app / "od").glob("*.xdd"))
    if not xdds:
        sys.exit(f"no .xdd in {app / 'od'}")
    cli = os.environ.get("CANOPENEDITOR_CLI", DEFAULT_CLI)
    if not Path(cli).exists():
        sys.exit(f"CANopenEditor CLI not found: {cli} (set CANOPENEDITOR_CLI)")

    eds_dir = REPO / "bench" / "eds"
    eds_dir.mkdir(parents=True, exist_ok=True)
    for xdd in xdds:
        run_cli(cli, xdd, xdd.parent / "OD.c", "CanOpenNodeV4")
        run_cli(cli, xdd, eds_dir / (xdd.stem + ".eds"), "ElectronicDataSheet")
        print(f"{xdd.name}: OD.c, OD.h, bench/eds/{xdd.stem}.eds written")


if __name__ == "__main__":
    main()
