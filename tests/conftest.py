"""Put tools/ and tests/ on sys.path so that update.py, flash_all.py, od_export.py and fake_node.py can be imported."""

import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
for p in (REPO / "tools", Path(__file__).resolve().parent):
    if str(p) not in sys.path:
        sys.path.insert(0, str(p))
