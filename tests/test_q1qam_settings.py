"""What our tab shows follows the driver's settings, those SteamVR's file leaves out included (src/q1qam/q1qamd, state)."""
import json
import os
import runpy
from pathlib import Path

import pytest

from conftest import ROOT

DEFAULTS = Path(ROOT) / "src/steamvr-quest1/quest1/resources/settings/default.vrsettings"


@pytest.fixture
def q1qamd(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    monkeypatch.setenv("Q1QAM_DEFAULTS", str(DEFAULTS))
    g = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["state"].__globals__
    file = tmp_path / "steamvr.vrsettings"
    g.update(SETTINGS=[str(file)], MODE_FILE=str(tmp_path / "mode"), REQ_FILE=str(tmp_path / "request"))
    clock = [1000]

    def user(**driver):
        file.write_text(json.dumps({"driver_quest1": driver, "steamvr": {}}))
        clock[0] += 1
        os.utime(file, (clock[0], clock[0]))
    g["user"] = user
    return g


def test_only_the_automatic_switch_was_turned_off(q1qamd):
    """2026-12-23: SteamVR writes no setting that has its default value, so the file had no handTracking: no button."""
    q1qamd["user"](handAutoSwitch=False)
    st = q1qamd["state"]()
    assert st["handTracking"] and not st["handAutoSwitch"]
    assert q1qamd["request_mode"]("hands")
    assert Path(q1qamd["REQ_FILE"]).read_text() == "hands"


def test_the_user_s_values_win(q1qamd):
    q1qamd["user"](handTracking=False, handAutoSwitch=False)
    assert not q1qamd["state"]()["handTracking"]
    assert not q1qamd["request_mode"]("hands")
    q1qamd["user"](muteMicUnworn=True)
    assert q1qamd["mute_conf"]() == {"mic": True, "sound": False}


def test_nothing_written_yet(q1qamd):
    st = q1qamd["state"]()
    assert st["handTracking"] and st["handAutoSwitch"]


def test_no_defaults_file(q1qamd):
    q1qamd["DEFAULTS"] = "/nowhere"
    q1qamd["user"](handAutoSwitch=False)
    assert q1qamd["state"]()["handTracking"]
