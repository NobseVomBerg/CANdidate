"""Put tools/ and tests/ on sys.path so that update.py, flash_all.py, od_export.py and fake_node.py can be imported."""

import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
for p in (REPO / "tools", Path(__file__).resolve().parent):
    if str(p) not in sys.path:
        sys.path.insert(0, str(p))


def pytest_configure(config):
    # python-canopen's WritableStream.close() runs again from __del__ after an aborted transfer; the warning shows up
    # in whatever test the garbage collector happens to run in.
    config.addinivalue_line("filterwarnings", "ignore::pytest.PytestUnraisableExceptionWarning")
