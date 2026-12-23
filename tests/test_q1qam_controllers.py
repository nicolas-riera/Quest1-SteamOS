"""The Touch controllers in our quick menu tab (src/q1qam/q1qamd): the list, identify and forget. Made-up ids."""
import runpy
from pathlib import Path

import pytest

from conftest import ROOT

L1, L2, R = "1111111111111111", "2222222222222222", "AAAAAAAAAAAAAAAA"


@pytest.fixture
def qam(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    g = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["controllers"].__globals__
    calls, paired = [], {L1, L2, R.lower()}

    def hal(*args):
        calls.append(args)
        if args[0] == "unpair":
            paired.discard(args[1].lower())
        return "".join(i + "\n" for i in paired)

    (tmp_path / "pairing").mkdir()
    (tmp_path / "controllers").write_text("%s 2 1\n%s 1 0 2\n%s 1 1 4\n" % (R, L1, L2))
    (tmp_path / "battery").write_text("11111111 100\n22222222 80\n")
    g.update(CTL_FILE=str(tmp_path / "controllers"), CTL_BATTERY=str(tmp_path / "battery"),
             IDENTIFY=str(tmp_path / "pairing" / "identify"), pair_hal=hal, log=lambda *a: None)
    g["calls"], g["dir"] = calls, tmp_path
    return g


def test_list(qam):
    lst = qam["controllers"]()
    assert [(c["hand"], c["connected"], c["battery"], c["model"]) for c in lst] == [
        ("left", True, 80, "Quest 2"), ("left", False, None, "Quest 1"),  # no old charge for one that is off
        ("right", True, None, None)]
    assert [c["identify"] for c in lst] == [True, False, True]
    assert not any(i in str(lst) for i in (L1, L2, R))
    assert len({c["key"] for c in lst}) == 3


def test_forget_one_of_two(qam):
    off = qam["controllers"]()[1]
    assert qam["controller_do"]({"key": off["key"], "do": "forget"})
    assert ("unpair", L1) in qam["calls"]
    # the file still has it: the HAL's list decides
    assert [(c["hand"], c["connected"]) for c in qam["controllers"]()] == [("left", True), ("right", True)]


def test_identify(qam):
    right, off = qam["controllers"]()[2], qam["controllers"]()[1]
    assert qam["controller_do"]({"key": right["key"], "do": "identify"})
    assert (qam["dir"] / "pairing" / "identify").read_text() == "right"
    assert not qam["controller_do"]({"key": off["key"], "do": "identify"})
    assert not qam["controller_do"]({"key": "unknown", "do": "forget"})
    assert not [c for c in qam["calls"] if c[0] == "unpair"]


def test_no_answer_from_the_hal_keeps_the_list(qam):
    qam["pair_hal"] = lambda *a: None
    assert len(qam["controllers"]()) == 3
    assert not qam["controller_do"]({"key": qam["controllers"]()[0]["key"], "do": "forget"})
