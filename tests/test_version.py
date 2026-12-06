"""version_parse() from components/candidate_common/version.c, compiled with the host C compiler."""

import shutil
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parent.parent


def find_compiler():
    for name in ("cc", "gcc", "clang"):
        path = shutil.which(name)
        if path:
            return path
    return None


def test_version_parse(tmp_path):
    cc = find_compiler()
    if cc is None:
        pytest.skip("no host C compiler")
    exe = tmp_path / ("version_test.exe" if sys.platform == "win32" else "version_test")
    cmd = [
        cc,
        "-Wall",
        "-Werror",
        "-I", str(REPO / "tests" / "host" / "stubs"),
        "-I", str(REPO / "components" / "candidate_common" / "include"),
        str(REPO / "tests" / "host" / "version_test.c"),
        str(REPO / "components" / "candidate_common" / "version.c"),
        "-o", str(exe),
    ]
    build = subprocess.run(cmd, capture_output=True, text=True)
    assert build.returncode == 0, build.stdout + build.stderr
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    except OSError as e:
        # in the ESP-IDF environment "clang" / "gcc" can be a cross compiler: its output does not run here
        pytest.skip(f"{cc} does not build for this machine ({e})")
    assert run.returncode == 0, run.stdout + run.stderr
