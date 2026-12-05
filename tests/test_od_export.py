"""The layout number of tools/od_export.py (compute_layout)."""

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
