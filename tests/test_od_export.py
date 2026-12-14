"""tools/od_export.py: the layout number (compute_layout), the merge of module fragments into a setup's OD and the
modules of a setup file."""

import re

import pytest

import od_export

OD_H = """
typedef struct {
    uint32_t x1014_COB_ID_EMCY;
    uint16_t x1017_producerHeartbeatTime;
    struct {
        uint8_t highestSub_indexSupported;
        uint32_t vendor_ID;
    } x1018_identity;
} OD_PERSIST_COMM_t;
"""


def test_layout_is_32_bit_number():
    n = od_export.compute_layout(OD_H)
    assert isinstance(n, int) and 0 <= n <= 0xFFFFFFFF


def test_whitespace_does_not_change_the_number():
    squeezed = " ".join(OD_H.split())
    spaced = OD_H.replace("    ", "\t").replace("\n", "\r\n\r\n")
    base = od_export.compute_layout(OD_H)
    assert od_export.compute_layout(squeezed) == base
    assert od_export.compute_layout(spaced) == base
    assert od_export.compute_layout("/* other text */\n" + OD_H + "\n#define X 1\n") == base


@pytest.mark.parametrize(
    "old, new",
    [
        ("uint16_t x1017", "uint32_t x1017"),  # type of a member
        ("x1014_COB_ID_EMCY", "x1014_COB_ID_EMCY2"),  # name of a member
        ("    uint32_t x1014_COB_ID_EMCY;\n", ""),  # member removed
        ("uint32_t vendor_ID;", "uint32_t vendor_ID;\n        uint32_t productCode;"),  # member added
    ],
)
def test_changed_member_changes_the_number(old, new):
    assert old in OD_H
    assert od_export.compute_layout(OD_H.replace(old, new)) != od_export.compute_layout(OD_H)


def test_missing_definition_is_an_error():
    with pytest.raises(ValueError):
        od_export.compute_layout("typedef struct { int a; } OD_RAM_t;")
    with pytest.raises(ValueError):
        od_export.compute_layout("")


# --- the OD of a setup ---------------------------------------------------------------------------------------------
def xdd(types="", params="", objects=""):
    """A small XDD in the layout CANopenEditor writes, with these list items."""
    return f"""<?xml version="1.0" encoding="utf-8"?>
<ISO15745ProfileContainer xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xmlns="http://www.canopen.org/xml/1.1">
  <ISO15745Profile>
    <ProfileBody xmlns:q1="http://www.canopen.org/xml/1.1" xsi:type="q1:ProfileBody_Device_CANopen" xmlns="">
      <q1:ApplicationProcess>
        <q1:dataTypeList>
{types}        </q1:dataTypeList>
        <q1:parameterList>
{params}        </q1:parameterList>
      </q1:ApplicationProcess>
    </ProfileBody>
  </ISO15745Profile>
  <ISO15745Profile>
    <ProfileBody xmlns:q2="http://www.canopen.org/xml/1.1" xsi:type="q2:ProfileBody_CommunicationNetwork_CANopen" xmlns="">
      <ApplicationLayers>
        <q2:CANopenObjectList>
{objects}        </q2:CANopenObjectList>
      </ApplicationLayers>
    </ProfileBody>
  </ISO15745Profile>
</ISO15745ProfileContainer>
"""


DISABLED = '            <q1:property name="CO_disabled" value="true" />\n'


def var(index, name, disabled=False):
    """A VAR object (u16): (data type, parameters, object list entry)."""
    param = (f'          <q1:parameter uniqueID="UID_OBJ_{index:04X}" access="readWrite">\n'
             f'            <label lang="en">{name}</label>\n'
             "            <UINT />\n"
             '            <q1:defaultValue value="0x0000" />\n'
             + (DISABLED if disabled else "")
             + "          </q1:parameter>\n")
    obj = (f'          <CANopenObject index="{index:04X}" name="{name}" objectType="7" PDOmapping="no" '
           f'uniqueIDRef="UID_OBJ_{index:04X}" />\n')
    return "", param, obj


def record(index, name, subs, disabled=False):
    """A RECORD with sub 0 (u8) and subs 1..subs (u32): (data type, parameters, object list entry)."""
    types = [f'          <q1:struct name="{name}" uniqueID="UID_REC_{index:04X}">\n']
    params = [f'          <q1:parameter uniqueID="UID_OBJ_{index:04X}">\n'
              f'            <q1:dataTypeIDRef uniqueIDRef="UID_REC_{index:04X}" />\n'
              + (DISABLED if disabled else "")
              + "          </q1:parameter>\n"]
    objects = [f'          <CANopenObject index="{index:04X}" name="{name}" objectType="9" '
               f'uniqueIDRef="UID_OBJ_{index:04X}" subNumber="{subs + 1}">\n']
    for sub in range(subs + 1):
        uid, kind = f"{index:04X}{sub:02X}", "USINT" if sub == 0 else "UDINT"
        types.append(f'            <q1:varDeclaration name="Sub {sub}" uniqueID="UID_RECSUB_{uid}">\n'
                     f"              <{kind} />\n"
                     "            </q1:varDeclaration>\n")
        params.append(f'          <q1:parameter uniqueID="UID_SUB_{uid}">\n'
                      f'            <label lang="en">Sub {sub}</label>\n'
                      f"            <{kind} />\n"
                      "          </q1:parameter>\n")
        objects.append(f'            <CANopenSubObject subIndex="{sub:02X}" name="Sub {sub}" objectType="7" '
                       f'PDOmapping="no" uniqueIDRef="UID_SUB_{uid}" />\n')
    types.append("          </q1:struct>\n")
    objects.append("          </CANopenObject>\n")
    return "".join(types), "".join(params), "".join(objects)


def build(*objects):
    """An XDD with these objects ((data type, parameters, object list entry), ...)."""
    return xdd(*("".join(parts) for parts in zip(*objects)))


BASE = build(var(0x1000, "Device type"), record(0x1801, "TPDO communication parameter", 2, disabled=True),
             record(0x2000, "Device info", 2))


def test_without_fragments_the_base_comes_back_unchanged():
    assert od_export.merge(BASE, []) == BASE


def test_the_objects_of_a_fragment_are_added_in_index_order():
    merged = od_export.merge(BASE, [("climate.xdd", build(var(0x6000, "Inputs"), record(0x2200, "Climate", 3)))])
    new = {"2200", "2200sub0", "2200sub1", "2200sub2", "2200sub3", "6000"}
    assert od_export.enabled_entries(merged) == od_export.enabled_entries(BASE) | new
    indices = re.findall(r'<CANopenObject index="([0-9A-F]{4})"', merged)
    assert indices == sorted(indices)


def test_a_fragment_replaces_an_object_the_base_has_disabled():
    merged = od_export.merge(BASE, [("climate.xdd", build(record(0x1801, "TPDO communication parameter", 3)))])
    assert merged.count('<CANopenObject index="1801"') == 1
    assert merged.count('uniqueID="UID_OBJ_1801"') == 1
    assert {"1801", "1801sub3"} <= od_export.enabled_entries(merged)
    assert "1801" not in od_export.enabled_entries(BASE)


@pytest.mark.parametrize(
    "fragments, message",
    [
        ([("a.xdd", build(record(0x2000, "Device info", 3)))], "0x2000 is in use in the base"),
        ([("a.xdd", build(var(0x6000, "A"))), ("b.xdd", build(var(0x6000, "B")))], "0x6000 is in a.xdd and in b.xdd"),
        ([("a.xdd", build(var(0x2200, "X", disabled=True)))], "is disabled"),
        ([("a.xdd", xdd(params=var(0x2200, "X")[1]))], "each object needs"),
        ([("a.xdd", xdd(objects=var(0x2200, "X")[2]))], "each object needs"),
        ([("a.xdd", xdd(params=record(0x2200, "X", 1)[1], objects=record(0x2200, "X", 1)[2]))],
         "without its uniqueID"),
    ],
)
def test_what_the_merge_refuses(fragments, message):
    with pytest.raises(od_export.MergeError, match=message):
        od_export.merge(BASE, fragments)


def test_enabled_modules_reads_the_enable_lines_of_a_setup():
    text = ("# climate only\nCONFIG_CANDIDATE_CLIMATE_ENABLE=y\nCONFIG_CANDIDATE_CLIMATE_BMP085=y\n"
            "# CONFIG_CANDIDATE_MOTION_ENABLE is not set\nCONFIG_CANDIDATE_DISPLAY_ENABLE=n\n")
    assert od_export.enabled_modules(text) == ["climate"]


def test_the_xdd_crc_ignores_line_ends_only():
    assert od_export.xdd_crc(BASE) == od_export.xdd_crc(BASE.replace("\n", "\r\n"))
    assert od_export.xdd_crc(BASE) != od_export.xdd_crc(BASE.replace("Device info", "Device data"))
