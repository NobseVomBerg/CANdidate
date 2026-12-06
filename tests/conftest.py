"""Put tools/ and tests/ on sys.path so that update.py, flash_all.py, od_export.py and fake_node.py can be imported,
and the plugin package and its test helpers (cob_candidate.download, images.make_app_image)."""

import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PLUGIN = REPO / "bench" / "plugin"
for p in (REPO / "tools", Path(__file__).resolve().parent, PLUGIN, PLUGIN / "tests"):
    if str(p) not in sys.path:
        sys.path.insert(0, str(p))


def pytest_configure(config):
    # python-canopen's WritableStream.close() runs again from __del__ after an aborted transfer; the warning shows up
    # in whatever test the garbage collector happens to run in.
    config.addinivalue_line("filterwarnings", "ignore::pytest.PytestUnraisableExceptionWarning")
