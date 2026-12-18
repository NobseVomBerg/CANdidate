"""The plugin in a bench on the demo bus: what the package seeds, the SWDL page's download, the
switch between the two apps and the negative test step, all without a board."""
from __future__ import annotations

import asyncio

import pytest

pytest.importorskip("canopen_bench")

import canopen_bench.core as core  # noqa: E402
from canopen_bench.core import Bench  # noqa: E402
from canopen_bench.db import Db  # noqa: E402
from canopen_bench.panelspec import load_panels  # noqa: E402
from images import make_app_image  # noqa: E402

from cob_candidate.demo import FW_VERSION  # noqa: E402
from cob_candidate.download import PRODUCT_BL, PRODUCT_FW  # noqa: E402
from cob_candidate.image import version_code  # noqa: E402
from cob_candidate.plugin import SETUPS, CandidatePlugin  # noqa: E402
from cob_candidate.steps import DownloadStep, WaitAppStep  # noqa: E402


@pytest.fixture
def firmware(tmp_path):
    folder = tmp_path / "firmware"
    folder.mkdir()
    # larger than the 100000 bytes TC9104 keeps of it
    # a version the simulated FW does not run, so an update shows
    (folder / "candidate_fw.bin").write_bytes(make_app_image(version="0.7.0", payload=150000))
    return folder


@pytest.fixture
def bench(tmp_path, firmware, monkeypatch):
    """A scanned demo bench with only this plugin. The registry orders the rows by file name,
    so the bootloader's row comes first: nodes 1 and 2 start in their bootloader without a FW,
    node 3 runs its FW."""
    monkeypatch.setattr(core, "SCAN_DELAY_S", 0.02)
    monkeypatch.setattr(core, "EDS_RECHECK_S", 0.0)
    b = Bench(Db(tmp_path / "demo.db"), plugins=[CandidatePlugin()])
    b.dispatch("set_adapter", {"adapter": "demo"})
    b.dispatch("connect_toggle", {})
    b.paths["fw"] = str(firmware)
    _run(b, lambda: b.dispatch("scan", {}))
    return b


def _run(bench, start):
    """Call ``start`` inside an event loop and wait for every task it spawned."""
    async def go():
        start()
        pending = set(bench._tasks)
        if pending:
            await asyncio.wait(pending, timeout=10)
    asyncio.run(go())


def _dev(bench, node):
    return next(d for d in bench.devices if d["node"] == node)


def _swdl(bench, node):
    return asyncio.run(bench._swdl_download("candidate_fw.bin", [node], "sdo", lambda: False))


def _step(bench, node, **val):
    step = DownloadStep()
    assert step.validate(val) is None
    return asyncio.run(step.execute(bench, bench.bus, node, val, {}, {}))


def _settle(bench):
    """What the tick loop does after a boot-up: drain the frames, read again what is due."""
    for _ in range(len(bench.devices) + 1):
        bench._drain_frames()
        bench._recheck_eds()


def test_the_package_seeds_both_identities_and_their_files(bench):
    rows = {e["file"]: e for e in bench.db.eds_list()}
    assert rows["candidate_fw.eds"]["ident"] == "0x0·0x43440001"
    assert rows["candidate_bl.eds"]["ident"] == "0x0·0x43440002"
    assert (bench.db.eds_dir / "candidate_fw.eds").is_file()
    assert [d["eds"] for d in bench.devices] == ["candidate_bl.eds", "candidate_bl.eds",
                                                 "candidate_fw.eds"]


def test_the_firmware_folder_lists_a_candidate_fw_image_and_nothing_else(bench, firmware):
    plugin = CandidatePlugin()
    described = plugin.describe_firmware(firmware / "candidate_fw.bin")
    assert described["ver"] == "0.7.0" and "CRC-32" in described["meta"]
    (firmware / "candidate_bl.bin").write_bytes(make_app_image(project="candidate_bl"))
    (firmware / "notes.txt").write_text("not an image")
    assert plugin.describe_firmware(firmware / "candidate_bl.bin") is None
    assert plugin.describe_firmware(firmware / "notes.txt") is None


def test_the_test_cases_and_panels_load(bench):
    loaded = {tid: tc for tid, tc in bench.testcases.items() if tid.startswith(("91", "94"))} \
        if getattr(bench, "testcases", None) else {}
    if not loaded:
        bench._load_testcases(log=False)
        loaded = {tid: tc for tid, tc in bench.testcases.items() if tid.startswith(("91", "94"))}
    shipped = sorted(f.name.split("_")[0][2:] for f in
                     (CandidatePlugin().testcase_dirs()[0]).glob("TC*.yaml"))
    assert sorted(loaded) == shipped and len(shipped) == 41
    assert all(tc.error is None for tc in loaded.values()), {t: c.error for t, c in loaded.items()}
    panels = load_panels(CandidatePlugin().object_panels())
    assert sorted(p.name for p in panels) == ["CANdidate BL", "CANdidate FW"]
    # nothing of CANdidate's in the addressing box: its commands are values in the panels
    assert not [b for b in bench._flow_buttons() if b["label"].startswith("CANdidate")]


def test_the_command_objects_read_as_names(bench):
    symbols = bench.symbols_for("candidate")
    assert [symbols.value(n) for n in ("stop", "start", "reset", "clear")] == [0, 1, 2, 3]
    assert symbols.value("save") == 0x65766173 and symbols.value("load") == 0x64616F6C
    for key, table in (("0x1F51:01", "eProgramControl"), ("0x1010:01", "eStoreParameters"),
                       ("0x1011:01", "eRestoreParameters")):
        assert [f.table for f in bench._fields_for(key, "candidate")] == [table]
    panels = {p.name: p for p in load_panels(CandidatePlugin().object_panels())}
    for panel in panels.values():
        enums = {(int(f.idx, 16), int(f.sub, 16)) for g in panel.groups for f in g.fields
                 if f.widget == "enum" and f.rw}
        assert {(0x1F51, 1), (0x1010, 1), (0x1011, 1)} <= enums, panel.name


def test_an_update_from_the_fw(bench):
    node = 3
    verdict, said = _swdl(bench, node)
    assert verdict == "ok", said
    assert bench.swdl_phase[node] == "done" and bench.swdl_prog[node] == 100
    assert bench.bus.sdo_read(node, "0x100A", "00").value == "0.7.0"
    assert bench.bus.sdo_read(node, "0x1018", "02").value == f"0x{PRODUCT_FW:08X}"


def test_an_update_from_a_bootloader_without_a_fw_starts_it_and_the_eds_follows(bench):
    node = 1
    assert _dev(bench, node)["eds"] == "candidate_bl.eds"
    verdict, said = _swdl(bench, node)
    assert verdict == "ok", said
    _settle(bench)
    dev = _dev(bench, node)
    assert (dev["eds"], dev["ident"], dev["fw"]) == ("candidate_fw.eds", "0x0·0x43440001", "0.7.0")


def test_the_fw_goes_to_its_bootloader_and_back(bench):
    node = 3
    assert bench.bus.sdo_write(node, "0x1F51", "01", "0x00").ok
    _settle(bench)
    assert _dev(bench, node)["eds"] == "candidate_bl.eds"
    assert bench.bus.sdo_read(node, "0x6200", "01").abort.startswith("0x06020000")   # FW only
    assert bench.bus.sdo_write(node, "0x1F51", "01", "0x01").ok
    _settle(bench)
    assert _dev(bench, node)["eds"] == "candidate_fw.eds"


def test_a_bootloader_without_a_fw_refuses_to_start_it(bench):
    res = bench.bus.sdo_write(1, "0x1F51", "01", "0x01")
    assert not res.ok and res.abort.startswith("0x08000022")


def test_program_control_answers_like_the_board(bench):
    clear_in_the_fw = bench.bus.sdo_write(3, "0x1F51", "01", "0x03")
    assert not clear_in_the_fw.ok and clear_in_the_fw.abort.startswith("0x08000022")
    for node in (1, 3):                                   # a bootloader and a FW
        out_of_range = bench.bus.sdo_write(node, "0x1F51", "01", "0x04")
        assert not out_of_range.ok and out_of_range.abort.startswith("0x06090030")


def test_another_project_is_refused_at_the_header_and_the_fw_stays(bench):
    verdict, said = _step(bench, 3, file="candidate_fw.bin", project="candidate_xx",
                          expect_abort="0x08000020", expect_status="0x06")
    assert verdict == "ok", said
    assert bench.bus.sdo_write(3, "0x1F51", "01", "0x01").ok   # the installed FW still starts


def test_a_cut_image_and_a_flipped_bit_are_refused_at_the_end_and_the_fw_stays(bench):
    for change in ({"cut": 5000}, {"flip": 3000}):
        verdict, said = _step(bench, 3, file="candidate_fw.bin", expect_abort="0x08000020",
                              expect_status="0x06", **change)
        assert verdict == "ok", (change, said)
    # both went into the other slot: the installed FW is untouched and starts
    assert bench.bus.sdo_read(3, "0x2000", "03").value == f"0x{version_code(FW_VERSION):08X}"
    assert bench.bus.sdo_write(3, "0x1F51", "01", "0x01").ok
    assert bench.bus.sdo_read(3, "0x100A", "00").value == FW_VERSION


def test_the_step_fails_where_the_node_answers_otherwise(bench):
    verdict, said = _step(bench, 3, file="candidate_fw.bin", expect_abort="0x08000020")
    assert verdict == "fail" and "expected abort 0x08000020, got none" in said


def test_stopping_halfway_needs_a_bus_that_transfers_in_pieces(bench):
    verdict, said = _step(bench, 3, file="candidate_fw.bin", stop_at="50%", expect_status="0x02")
    assert verdict == "error" and "demo bus" in said


def test_the_page_refuses_what_is_no_candidate_fw(bench, firmware):
    (firmware / "candidate_bl.bin").write_bytes(make_app_image(project="candidate_bl"))
    verdict, said = asyncio.run(bench._swdl_download("candidate_bl.bin", [3], "sdo", lambda: False))
    assert verdict == "fail"
    assert any("is no CANdidate firmware image" in log["msg"] for log in bench.logs)


def test_product_codes_match_the_seeded_rows():
    rows = {r["file"]: r["ident"] for r in CandidatePlugin().seed_eds()}
    assert rows["candidate_fw.eds"].endswith(f"0x{PRODUCT_FW:X}")
    assert rows["candidate_bl.eds"].endswith(f"0x{PRODUCT_BL:X}")


def test_the_system_tests_pass_on_the_demo_bus_except_the_one_that_needs_pieces(bench):
    for d in bench.devices:
        d["sel"] = d["node"] == 3
    bench._load_testcases(log=False)
    verdicts = {tid: asyncio.run(bench._exec_case(tid))[0]
                for tid in ("9101", "9102", "9103", "9104", "9105", "9106", "9107",
                            "9111", "9112", "9120", "9140", "9142", "9143", "9144")}
    # 9105 and 9107 need a transfer in pieces; 9112 sends 4 bytes to a 16-bit object, and the
    # demo bus does not check sizes. Everything else the demo simulates.
    assert verdicts == {"9101": "PASS", "9102": "PASS", "9103": "PASS", "9104": "PASS",
                        "9105": "ERROR", "9106": "PASS", "9107": "ERROR", "9111": "PASS",
                        "9112": "FAIL",
                        "9120": "PASS", "9140": "PASS", "9142": "PASS", "9143": "PASS",
                        "9144": "PASS"}


def test_a_selected_bootloader_shows_its_objects(bench):
    """0x1F50:01 is a domain written ``DefaultValue=`` in candidate_bl.eds. A bench before
    1.0.206 could not build the object list from it, and the page stood still for as long as
    a node in its bootloader was the selected device."""
    assert _dev(bench, 1)["eds"] == "candidate_bl.eds"
    bench.dispatch("dev_toggle", {"node": 1})
    state = bench.snapshot()
    assert state is not None
    built = bench._catalog_from_eds("candidate_bl.eds")
    assert not isinstance(built, str), built
    rows = {(row[0], row[1]): row for group in built[0].values() for row in group}
    assert rows[("0x1F50", "01")][5] == "—"


def _wait_app(bench, node, **val):
    step = WaitAppStep()
    assert step.validate(val) is None, step.validate(val)
    return asyncio.run(step.execute(bench, bench.bus, node, val, {}, {}))


def test_wait_app_waits_for_the_product_code_of_the_app(bench):
    assert _wait_app(bench, 3, app="fw") == ("ok", "node 03: the FW answers")
    assert bench.bus.sdo_write(3, "0x1F51", "01", "0x00").ok          # to the bootloader
    assert _wait_app(bench, 3, app="bl")[0] == "ok"
    verdict, said = _wait_app(bench, 3, app="fw", timeout=0.3)
    assert verdict == "fail", said
    assert "the FW did not answer within 0.3 s" in said and "answered the bootloader" in said


@pytest.mark.parametrize("val, error", [
    ({}, "needs {app: fw} or {app: bl}"),
    ({"app": "xx"}, "needs {app: fw} or {app: bl}"),
    ({"app": "fw", "wait": 1}, "unknown key(s) wait"),
    ({"app": "fw", "timeout": "soon"}, "is no number of seconds"),
    ({"app": "fw", "timeout": 0}, "more than 0 s"),
])
def test_wait_app_says_what_is_wrong_with_it(val, error):
    assert error in (WaitAppStep().validate(val) or "")


def test_the_module_mask_is_the_fws_and_the_bootloader_has_none(bench):
    assert bench.bus.sdo_read(3, "0x2000", "05").value == "0x00000000"   # the reference build
    res = bench.bus.sdo_read(1, "0x2000", "05")                            # a bootloader
    assert not res.ok and res.abort.startswith("0x06090011"), res
    for index, sub in (("0x2400", "01"), ("0x2100", "01"), ("0x6200", "01")):
        res = bench.bus.sdo_read(1, index, sub)
        assert not res.ok and res.abort.startswith("0x06020000"), (index, sub, res)


def test_the_fw_panel_takes_every_setup_and_shows_the_display_where_the_build_has_it():
    panels = {p.name: p for p in load_panels(CandidatePlugin().object_panels())}
    fw = panels["CANdidate FW"]
    for eds in ("candidate_fw.eds", "candidate_fw_tft.eds"):
        assert fw.matches({"eds": eds, "name": "CANdidate FW"}), eds
    assert not fw.matches({"eds": "candidate_bl.eds", "name": "CANdidate BL"})
    display = next(g for g in fw.groups if g.title == "Display")
    assert display.when.holds("0x00000004") and not display.when.holds("0x00000000")
    assert display.when.holds(None)                         # not read yet: shown
    # page, the four lines and the brightness can be written, the status not
    assert [f.rw for f in display.fields] == [True] * 6 + [False]


def test_the_display_page_and_status_read_as_names(bench):
    symbols = bench.symbols_for("candidate")
    assert [symbols.value(n) for n in ("status_page", "text_page")] == [0, 1]
    assert [symbols.value(n) for n in ("answered", "no_answer", "start_failed")] == [0, 1, 2]
    for key, table in (("0x2400:01", "eDisplayPage"), ("0x2400:07", "eDisplayStatus")):
        assert [f.table for f in bench._fields_for(key, "candidate")] == [table]


def test_every_setup_eds_has_a_row_and_every_row_its_file():
    shipped = {p.name for p in (CandidatePlugin().eds_dirs()[0]).glob("candidate_fw_*.eds")}
    assert shipped == {f"candidate_fw_{setup}.eds" for setup in SETUPS}
    rows = {r["file"]: r for r in CandidatePlugin().seed_eds()}
    for setup, mask in SETUPS.items():
        row = rows[f"candidate_fw_{setup}.eds"]
        assert row["ident"] == rows["candidate_fw.eds"]["ident"]
        assert row["when"] == {"index": "0x2000", "sub": "05", "value": f"0x{mask:08X}"}


def test_a_node_gets_its_setups_eds_by_the_module_mask(bench, monkeypatch):
    """A state row is no device of its own: the demo bus still makes three, and the FW one,
    answering mask 0 from its EDS, keeps the reference build's row."""
    assert [d["eds"] for d in bench.devices] == ["candidate_bl.eds", "candidate_bl.eds",
                                                 "candidate_fw.eds"]
    from canopen_bench.bus.interface import SdoResult

    fw = "0x0·0x43440001"
    assert bench._eds_for(3, fw)["file"] == "candidate_fw.eds"
    read = bench.bus.sdo_read

    def tft(node, index, sub):
        if (int(index, 16), int(sub, 16)) == (0x2000, 5):      # the bench writes "0x05"
            return SdoResult(ok=True, value="0x00000004")
        return read(node, index, sub)
    monkeypatch.setattr(bench.bus, "sdo_read", tft)
    assert bench._eds_for(3, fw)["file"] == "candidate_fw_tft.eds"


# -- the display module (TC94xx) --------------------------------------------

DISPLAY_CASES = ("9401", "9402", "9403", "9404", "9405", "9406", "9407")


@pytest.fixture
def tft(bench):
    """Node 3 as a build of setup tft. The demo bus makes no such device by itself: a setup's
    row is chosen by the module mask and is no demo device of its own. Made from the setup's
    EDS, the simulated FW answers that setup's mask and the bench gives the node that row."""
    row = next(e for e in bench.db.eds_list() if e["file"] == "candidate_fw_tft.eds")
    bench.bus._devices[3]["entry"] = row
    assert bench.bus.sdo_read(3, "0x2000", "05").value == f"0x{SETUPS['tft']:08X}"
    assert bench._eds_for(3, "0x0·0x43440001")["file"] == "candidate_fw_tft.eds"
    _dev(bench, 3)["eds"] = "candidate_fw_tft.eds"
    for d in bench.devices:
        d["sel"] = d["node"] == 3
    return bench


def _verdicts(bench, ids):
    bench._load_testcases(log=False)
    return {tid: asyncio.run(bench._exec_case(tid))[0] for tid in ids}


def test_the_display_cases_pass_on_a_build_with_the_display(tft):
    """Without the two that need an operator and the one that needs a node that stores."""
    assert _verdicts(tft, ("9401", "9402", "9403", "9404")) == {
        "9401": "PASS", "9402": "PASS", "9403": "PASS", "9404": "PASS"}
    # each case cleans up after itself
    for sub, left in (("01", "0x00"), ("02", "0x00"), ("05", "0x00"), ("06", "0x64")):
        assert tft.bus.sdo_read(3, "0x2400", sub).value == left, sub


def test_the_display_cases_are_skipped_on_a_build_without_it_and_in_the_bootloader(bench):
    for node in (3, 1):                         # the reference FW, a bootloader
        for d in bench.devices:
            d["sel"] = d["node"] == node
        assert set(_verdicts(bench, DISPLAY_CASES).values()) == {"SKIP"}, node


def test_the_simulated_display_refuses_what_the_fw_refuses(tft):
    write = tft.bus.sdo_write
    for sub, value in (("01", "0x02"), ("06", "0x65")):
        res = write(3, "0x2400", sub, value)
        assert not res.ok and res.abort.startswith("0x06090031"), (sub, res)
    twenty = "0x" + "41" * 20
    assert write(3, "0x2400", "02", twenty).ok
    res = write(3, "0x2400", "02", twenty + "41")
    assert not res.ok and res.abort.startswith("0x06070012"), res
    assert tft.bus.sdo_read(3, "0x2400", "02").value == twenty


def test_a_line_typed_into_the_panel_reaches_the_node_as_its_characters(tft):
    tft.dispatch("obj_view", {"view": "panel"})
    tft.dispatch("panel_set", {"idx": "0x2400", "sub": "02", "val": "Hello"})
    tft.dispatch("obj_write", {"idx": "0x2400", "sub": "02"})
    assert tft.bus.sdo_read(3, "0x2400", "02").value == "0x6F6C6C6548"
    panel = tft.snapshot()["objects"]["panel"]
    lines = {f["label"]: f["val"] for g in panel["groups"] if g["title"] == "Display"
             for f in g["fields"]}
    assert lines["Line 1"] == "Hello"
