"""Facts that live in more than one file."""

import re
from pathlib import Path

import pytest

import flash_all
import od_export
import update

REPO = Path(__file__).resolve().parent.parent
APPS = ["firmware", "bootloader_app"]
EDS = {"firmware": "candidate_fw.eds", "bootloader_app": "candidate_bl.eds"}
FLASH_END = 0x400000  # 4 MB


def partitions():
    result = {}
    for line in (REPO / "partitions.csv").read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, _type, _sub, offset, size = [f.strip() for f in line.split(",")][:5]
        result[name] = (int(offset, 0), int(size, 0))
    return result


def selftest_define(name):
    text = (REPO / "components" / "co_port_esp32" / "co_selftest.h").read_text(encoding="utf-8")
    m = re.search(rf"^#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)", text, re.M)
    assert m, f"{name} not found in co_selftest.h"
    return int(m.group(1), 0)


def eds_value(eds_name, key):
    text = (REPO / "bench" / "eds" / eds_name).read_text(encoding="utf-8")
    device_info = text.split("[DeviceInfo]", 1)[1].split("\n[", 1)[0]
    m = re.search(rf"^{key}\s*=\s*(\S+)", device_info, re.M)
    assert m, f"{key} not found in {eds_name}"
    return int(m.group(1), 0)


# --- partitions ----------------------------------------------------------------------------------------------------
def test_partitions_against_flash_all():
    p = partitions()
    assert p["otadata"] == flash_all.OTADATA
    assert p["ota_0"][0] == flash_all.FW_OFFSET
    assert p["fctry"] == (flash_all.FCTRY_OFFSET, flash_all.FCTRY_MAX)
    assert p["factory"][0] == 0x10000  # named in the docstring of flash_all.py, the IDF writes it from the build
    assert "0x10000" in flash_all.__doc__


def test_source_area_constants_agree():
    assert selftest_define("ST_SOURCE_FW_COPY") == flash_all.SOURCE_OFFSET
    assert selftest_define("ST_SOURCE_AREA") == flash_all.SOURCE_MAX


def test_source_area_behind_the_last_partition_and_inside_4mb():
    p = partitions()
    last_end = max(off + size for off, size in p.values())
    assert flash_all.SOURCE_OFFSET >= last_end
    assert flash_all.SOURCE_OFFSET + flash_all.SOURCE_MAX <= FLASH_END


def test_partitions_do_not_overlap_and_fit():
    spans = sorted(p for p in partitions().values())
    for (a_off, a_size), (b_off, _) in zip(spans, spans[1:]):
        assert a_off + a_size <= b_off
    assert spans[-1][0] + spans[-1][1] <= FLASH_END


# --- product codes -------------------------------------------------------------------------------------------------
def test_product_codes_against_eds():
    assert update.PRODUCT_FW == eds_value("candidate_fw.eds", "ProductNumber")
    assert update.PRODUCT_BL == eds_value("candidate_bl.eds", "ProductNumber")
    assert update.PRODUCT_FW != update.PRODUCT_BL


@pytest.mark.parametrize("eds", sorted(EDS.values()))
def test_vendor_number_is_zero(eds):
    assert eds_value(eds, "VendorNumber") == 0


# --- versions ------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("app", APPS)
def test_version_format(app):
    text = (REPO / app / "version.txt").read_text(encoding="utf-8").strip()
    m = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", text)
    assert m, f"{app}/version.txt: {text!r} is not major.minor.patch"
    assert all(0 <= int(g) <= 255 for g in m.groups())


# --- generated files -----------------------------------------------------------------------------------------------
@pytest.mark.parametrize("app", APPS)
def test_od_layout_matches_od_h(app):
    od = REPO / app / "od"
    expected = od_export.compute_layout((od / "OD.h").read_text(encoding="utf-8"))
    m = re.search(r"#define\s+OD_PERSIST_COMM_LAYOUT\s+0x([0-9A-Fa-f]+)U", (od / "od_layout.h").read_text(encoding="utf-8"))
    assert m, "OD_PERSIST_COMM_LAYOUT not found in od_layout.h"
    assert int(m.group(1), 16) == expected, f"{app}/od/od_layout.h is stale: run tools/od_export.py {app}"


@pytest.mark.parametrize("app", APPS)
def test_eds_objects_match_od_h(app):
    od_h = (REPO / app / "od" / "OD.h").read_text(encoding="utf-8")
    in_od = set(re.findall(r"^#define OD_ENTRY_H([0-9A-Fa-f]{4})\s+&OD->list", od_h, re.M))
    eds = (REPO / "bench" / "eds" / EDS[app]).read_text(encoding="utf-8")
    in_eds = {s.upper() for s in re.findall(r"^\[([0-9A-Fa-f]{4})\]\s*$", eds, re.M)}
    assert in_od, "no OD_ENTRY_Hxxxx found in OD.h"
    assert in_od - in_eds == set(), f"in OD.h, not in the EDS: {sorted(in_od - in_eds)}"
    assert in_eds - in_od == set(), f"in the EDS, not in OD.h: {sorted(in_eds - in_od)}"
