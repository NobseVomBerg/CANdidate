"""Facts that live in more than one file."""

import ast
import re
from pathlib import Path

import pytest

import flash_all
import od_export
from cob_candidate import download, image

REPO = Path(__file__).resolve().parent.parent
PACKAGE = REPO / "bench" / "plugin" / "cob_candidate"
APPS = ["firmware", "bootloader_app"]
EDS = {"firmware": "candidate_fw.eds", "bootloader_app": "candidate_bl.eds"}
FLASH_END = 0x400000  # 4 MB
SETUPS = od_export.setup_names()
# Every OD of the repo (tools/od_export.py): its folder and its EDS
ODS = {app: (f"{app}/od", eds) for app, eds in EDS.items()}
ODS.update({f"setup_{s}": (f"setups/{s}/od", f"candidate_fw_{s}.eds") for s in SETUPS})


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
    text = (PACKAGE / "eds" / eds_name).read_text(encoding="utf-8")
    device_info = text.split("[DeviceInfo]", 1)[1].split("\n[", 1)[0]
    m = re.search(rf"^{key}\s*=\s*(\S+)", device_info, re.M)
    assert m, f"{key} not found in {eds_name}"
    return int(m.group(1), 0)


def source_of(od):
    """(XDD text, modules) an OD is made from: the app's .xdd, for a setup the merge of tools/od_export.py."""
    if od.startswith("setup_"):
        return od_export.setup_xdd(od[len("setup_"):])
    folder, eds = ODS[od]
    return (REPO / folder / eds.replace(".eds", ".xdd")).read_text(encoding="utf-8"), []


# --- partitions ----------------------------------------------------------------------------------------------------
def test_partitions_against_flash_all():
    p = partitions()
    assert p["otadata"] == flash_all.OTADATA
    assert p["ota_0"][0] == flash_all.FW_OFFSET
    assert p["ota_1"][0] == flash_all.FW1_OFFSET
    assert p["ota_1"][1] == p["ota_0"][1]  # both FW slots take the same image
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
    assert download.PRODUCT_FW == eds_value("candidate_fw.eds", "ProductNumber")
    assert download.PRODUCT_BL == eds_value("candidate_bl.eds", "ProductNumber")
    assert download.PRODUCT_FW != download.PRODUCT_BL


def test_seed_eds_idents_carry_the_product_codes():
    text = (PACKAGE / "plugin.py").read_text(encoding="utf-8")
    for eds, product in (("candidate_fw.eds", download.PRODUCT_FW), ("candidate_bl.eds", download.PRODUCT_BL)):
        m = re.search(rf'"file":\s*"{eds}",\s*"dev":\s*"[^"]*",\s*"ident":\s*"0x0[^"]*?0x([0-9A-Fa-f]+)"', text)
        assert m, f"no seed_eds row for {eds} in plugin.py"
        assert int(m.group(1), 16) == product, f"{eds}: ident 0x{m.group(1)}, product code 0x{product:08X}"


# --- plugin package against the apps ---------------------------------------------------------------------------------
def test_max_image_size_is_the_ota_0_partition():
    assert image.MAX_SIZE == partitions()["ota_0"][1]


def test_head_size_is_the_bootloaders():
    text = (REPO / "bootloader_app" / "main" / "bl_image.h").read_text(encoding="utf-8")
    m = re.search(r"^#define\s+BL_IMAGE_HEAD_SIZE\s+(0x[0-9A-Fa-f]+|\d+)", text, re.M)
    assert m, "BL_IMAGE_HEAD_SIZE not found in bl_image.h"
    assert image.HEAD_SIZE == int(m.group(1), 0)


@pytest.mark.parametrize("constant, app", [("FW_VERSION", "firmware"), ("BL_VERSION", "bootloader_app")])
def test_demo_versions_are_the_apps(constant, app):
    # demo.py imports the bench, so it is read as text
    text = (PACKAGE / "demo.py").read_text(encoding="utf-8")
    m = re.search(rf'^{constant}\s*=\s*"([^"]+)"', text, re.M)
    assert m, f"{constant} not found in demo.py"
    assert m.group(1) == (REPO / app / "version.txt").read_text(encoding="utf-8").strip()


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


# --- generated files (every OD: both apps and every setup) ---------------------------------------------------------
@pytest.mark.parametrize("od", sorted(ODS))
def test_od_layout_matches_od_h(od):
    folder = REPO / ODS[od][0]
    expected = od_export.compute_layout((folder / "OD.h").read_text(encoding="utf-8"))
    m = re.search(r"#define\s+OD_PERSIST_COMM_LAYOUT\s+0x([0-9A-Fa-f]+)U", (folder / "od_layout.h").read_text(encoding="utf-8"))
    assert m, "OD_PERSIST_COMM_LAYOUT not found in od_layout.h"
    assert int(m.group(1), 16) == expected, f"{ODS[od][0]}/od_layout.h is stale: run python tools/od_export.py"


@pytest.mark.parametrize("od", sorted(ODS))
def test_od_is_made_from_the_current_xdd(od):
    # OD.c, OD.h and the EDS need CANopenEditor; od_layout.h names the XDD they were made from and its modules
    text, modules = source_of(od)
    layout = (REPO / ODS[od][0] / "od_layout.h").read_text(encoding="utf-8")
    m = re.search(r"#define\s+OD_XDD_CRC\s+0x([0-9A-Fa-f]+)U", layout)
    assert m, "OD_XDD_CRC not found in od_layout.h"
    assert int(m.group(1), 16) == od_export.xdd_crc(text), f"{ODS[od][0]} is stale: run python tools/od_export.py"
    assert re.findall(r"^#define OD_MOD_(\w+) 1$", layout, re.M) == [module.upper() for module in modules]


@pytest.mark.parametrize("od", sorted(ODS))
def test_eds_lists_the_objects_the_xdd_has_in_use(od):
    eds = (PACKAGE / "eds" / ODS[od][1]).read_text(encoding="utf-8")
    sections = {s.upper().replace("SUB", "sub")
                for s in re.findall(r"^\[([0-9A-Fa-f]{4}(?:sub[0-9A-Fa-f]+)?)\]\s*$", eds, re.M)}
    assert sections == od_export.enabled_entries(source_of(od)[0])


@pytest.mark.parametrize("od", sorted(ODS))
def test_eds_objects_match_od_h(od):
    od_h = (REPO / ODS[od][0] / "OD.h").read_text(encoding="utf-8")
    in_od = set(re.findall(r"^#define OD_ENTRY_H([0-9A-Fa-f]{4})\s+&OD->list", od_h, re.M))
    eds = (PACKAGE / "eds" / ODS[od][1]).read_text(encoding="utf-8")
    in_eds = {s.upper() for s in re.findall(r"^\[([0-9A-Fa-f]{4})\]\s*$", eds, re.M)}
    assert in_od, "no OD_ENTRY_Hxxxx found in OD.h"
    assert in_od - in_eds == set(), f"in OD.h, not in the EDS: {sorted(in_od - in_eds)}"
    assert in_eds - in_od == set(), f"in the EDS, not in OD.h: {sorted(in_eds - in_od)}"


@pytest.mark.parametrize("od", sorted(ODS))
def test_od_entries_are_in_index_order(od):
    # OD_find() of CANopenNode searches OD->list by halves
    od_h = (REPO / ODS[od][0] / "OD.h").read_text(encoding="utf-8")
    entries = [int(x, 16) for x in re.findall(r"^#define OD_ENTRY_H([0-9A-Fa-f]{4}) &OD->list", od_h, re.M)]
    assert entries and entries == sorted(entries)


# --- setups (docs/modules/README.md) -------------------------------------------------------------------------------
def test_every_setup_has_its_generated_files_and_nothing_else_has():
    folders = {p.name for p in (REPO / "setups").iterdir() if p.is_dir()}
    eds = {p.name[len("candidate_fw_"):-len(".eds")] for p in (PACKAGE / "eds").glob("candidate_fw_*.eds")}
    assert folders == set(SETUPS), "setups/<name>/ and setups/<name>.defaults come together"
    assert eds == set(SETUPS), "candidate_fw_<setup>.eds and setups/<setup>.defaults come together"
    for setup in SETUPS:
        for name in ("OD.c", "OD.h", "od_layout.h"):
            assert (REPO / "setups" / setup / "od" / name).is_file(), f"setups/{setup}/od/{name}: run tools/od_export.py"


@pytest.mark.parametrize("setup", SETUPS)
def test_a_setup_switches_modules_and_sets_no_pins(setup):
    assert re.fullmatch(r"[a-z][a-z0-9_]*", setup) and setup != "selftest", "setup names: lower case, digits, _"
    text = (REPO / "setups" / f"{setup}.defaults").read_text(encoding="utf-8")
    assert "_PIN_" not in text, "pins belong in boards/<name>.defaults"
    for module in od_export.enabled_modules(text):
        assert (REPO / "components" / f"mod_{module}").is_dir(), f"CONFIG_CANDIDATE_{module.upper()}_ENABLE: no module"


@pytest.mark.parametrize("setup", SETUPS)
def test_a_setup_eds_has_the_identity_of_the_fw(setup):
    assert eds_value(f"candidate_fw_{setup}.eds", "VendorNumber") == 0
    assert eds_value(f"candidate_fw_{setup}.eds", "ProductNumber") == download.PRODUCT_FW


def test_flash_all_builds_a_setup_in_its_own_folder():
    assert flash_all.build_dir("firmware", False, "climate") == REPO / "firmware" / "build_climate"
    assert flash_all.build_dir("bootloader_app", False, "climate") == REPO / "bootloader_app" / "build"
    fw = [str(c) for c in flash_all.build_cmd("firmware", "d1mini32", False, "climate")]
    assert fw[-1] == "build" and fw[fw.index("-B") + 1] == "build_climate"
    assert "SDKCONFIG=build_climate/sdkconfig" in fw and "SETUP=climate" in fw
    bl = [str(c) for c in flash_all.build_cmd("bootloader_app", "d1mini32", False, "climate")]
    assert not any(c.startswith("SETUP=") for c in bl)


# --- modules -------------------------------------------------------------------------------------------------------
def test_module_mask_bits_are_the_module_table():
    text = (REPO / "docs" / "modules" / "README.md").read_text(encoding="utf-8")
    table = {m.group(1): int(m.group(2)) for m in re.finditer(r"^\| `(\w+)` \|[^|]*\| (\d+) \|", text, re.M)}
    assert table and len(set(table.values())) == len(table), "one mask bit per module"
    header = (REPO / "firmware" / "main" / "modules.h").read_text(encoding="utf-8")
    for name, bit in re.findall(r"^#define MODULE_BIT_(\w+) \(1UL << (\d+)\)", header, re.M):
        assert table.get(name.lower()) == int(bit), f"MODULE_BIT_{name}: bit {bit}, module table {table.get(name.lower())}"


def test_plugin_setup_masks_are_the_modules_of_each_setup():
    # The plugin picks the EDS of a setup by its module mask (SETUPS in plugin.py): the OR of MODULE_BIT_<MOD>
    # (firmware/main/modules.h) over the modules of the setup's OD (OD_MOD_<MOD> in its od_layout.h)
    tree = ast.parse((PACKAGE / "plugin.py").read_text(encoding="utf-8"))
    plugin_setups = next(ast.literal_eval(node.value) for node in tree.body if isinstance(node, ast.Assign)
                         and any(getattr(target, "id", None) == "SETUPS" for target in node.targets))
    header = (REPO / "firmware" / "main" / "modules.h").read_text(encoding="utf-8")
    bits = {m.lower(): int(n) for m, n in re.findall(r"^#define MODULE_BIT_(\w+) \(1UL << (\d+)\)", header, re.M)}
    expected = {}
    for setup in SETUPS:
        layout = (REPO / "setups" / setup / "od" / "od_layout.h").read_text(encoding="utf-8")
        mask = 0
        for module in re.findall(r"^#define OD_MOD_(\w+) 1$", layout, re.M):
            assert module.lower() in bits, f"MODULE_BIT_{module} is missing in firmware/main/modules.h"
            mask |= 1 << bits[module.lower()]
        expected[setup] = mask
    assert plugin_setups == expected, "SETUPS in bench/plugin/cob_candidate/plugin.py does not match the setups"
