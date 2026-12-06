"""Tests of the CANopen Bench plugin.

The package is imported from its folder, not installed. ``image`` and ``download`` need nothing
else; the tests that drive a bench skip where ``canopen_bench`` cannot be imported, and the ones
on python-can's virtual bus use the simulated node from the repository's own ``tests/``.
"""
import sys
from pathlib import Path

PLUGIN = Path(__file__).resolve().parents[1]
REPO = PLUGIN.parents[1]
for folder in (PLUGIN, REPO / "tests", Path(__file__).resolve().parent):
    if str(folder) not in sys.path:
        sys.path.insert(0, str(folder))
