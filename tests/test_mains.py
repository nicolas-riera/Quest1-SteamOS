"""q1-mains (device/q1-mains.py): the tracking cameras' mains frequency from the setting and the time zone (#104).

No headset: Meta's preferences, systemd and the time zone are replaced. What only the headset shows (25 frames a second
at 50 Hz, the lamps' 10 Hz pulse gone) is in docs/tracking-6dof.md, "Mains frequency".
"""
import importlib.util
from pathlib import Path
from unittest.mock import patch

import pytest

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "q1-mains.py"


def load():
    spec = importlib.util.spec_from_file_location("q1_mains", SOURCE)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def zoneinfo(tmp_path):
    (tmp_path / "zone.tab").write_text(
        "# comment\nFR\t+4852+00220\tEurope/Paris\nUS\t+404251-0740023\tAmerica/New_York\n"
        "JP\t+353916+1394441\tAsia/Tokyo\nBR\t-2332-04637\tAmerica/Sao_Paulo\nAR\t-3436-05827\tAmerica/Argentina/Buenos_Aires\n")
    (tmp_path / "tzdata.zi").write_text("Z Europe/Paris 0:9:21 - LMT 1891\nL America/New_York US/Eastern\n")
    return str(tmp_path)


def test_country_and_frequency(tmp_path):
    m = load()
    zi = zoneinfo(tmp_path)
    assert m.country("Europe/Paris", zi) == "FR" and m.guess("FR") == 50
    assert m.country("US/Eastern", zi) == "US" and m.guess("US") == 60  # a link, through tzdata.zi
    assert m.guess(m.country("America/Sao_Paulo", zi)) == 60
    assert m.guess(m.country("America/Argentina/Buenos_Aires", zi)) == 50
    assert m.guess(m.country("Asia/Tokyo", zi)) == 50  # split country: Tokyo's
    assert m.country("Etc/UTC", zi) is None and m.guess(None) == 60  # what trackingservice takes without a value


def test_zone_from_localtime(tmp_path):
    m = load()
    link = tmp_path / "localtime"
    try:
        link.symlink_to("../usr/share/zoneinfo/Europe/Paris")
    except OSError:
        pytest.skip("no symbolic links here (Windows without the privilege)")
    assert m.zone(str(link)) == "Europe/Paris"


def test_preferences_for_a_setting():
    m = load()
    assert m.wanted("auto\n", 50) == (-1, 50)
    assert m.wanted("", 60) == (-1, 60)
    assert m.wanted("60\n", 50) == (60, 50)
    assert m.wanted("garbage", 50) == (-1, 50)
    # trackingservice's order: the setting, then the detected value, then 60
    assert m.effective(-1, 50) == 50 and m.effective(60, 50) == 60 and m.effective(-1, -1) == 60
    assert m.effective(None, None) == 60


class Stack:
    """Meta's preferences and the units; records what q1-mains does."""

    def __init__(self, electric, detected, zone="Europe/Paris", cc="FR", tracking=True, settings=True):
        self.p = {"electric_grid_line_frequency": electric, "detected_electric_grid_line_frequency": detected}
        self.zone, self.cc, self.tracking, self.settings = zone, cc, tracking, settings
        self.sets, self.restarts = [], 0

    def run(self, m, setting, tmp_path):
        f = tmp_path / "quest1-mains"
        if setting is not None:
            f.write_text(setting)
        elif f.exists():
            f.unlink()

        def put(k, v):
            self.p[k] = v
            self.sets.append((k, v))
            return True

        def active(unit):
            return {"android-settingsserver.service": self.settings,
                    "android-trackingservice.service": self.tracking}[unit]

        def restart():
            self.restarts += 1

        with patch.multiple(m, get=lambda k: self.p[k], put=put, active=active, restart_cameras=restart,
                            zone=lambda: self.zone, country=lambda z: self.cc):
            return m.apply(str(f))


def test_change_restarts_the_cameras_once(tmp_path):
    m = load()
    s = Stack(-1, 60)  # what the headset had: nothing set, detected 60 (2026-12-17)
    assert s.run(m, "auto\n", tmp_path) == 0
    assert s.sets == [("detected_electric_grid_line_frequency", 50)] and s.restarts == 1
    s.sets = []
    assert s.run(m, "auto\n", tmp_path) == 0  # SteamVR writes the file again at each start: nothing to do
    assert s.sets == [] and s.restarts == 1
    assert s.run(m, "60\n", tmp_path) == 0
    assert s.sets == [("electric_grid_line_frequency", 60)] and s.restarts == 2
    assert s.run(m, "auto\n", tmp_path) == 0
    assert s.p["electric_grid_line_frequency"] == -1 and s.restarts == 3


def test_same_frequency_set_differently_does_not_restart(tmp_path):
    m = load()
    s = Stack(-1, 50)
    assert s.run(m, "50\n", tmp_path) == 0  # auto already gave 50: the preference is stored, the cameras stay
    assert s.sets == [("electric_grid_line_frequency", 50)] and s.restarts == 0


def test_without_trackingservice_only_the_preferences(tmp_path):
    m = load()
    s = Stack(-1, 60, tracking=False)  # stack stopped for a sleep: it starts again with the new value
    assert s.run(m, "50\n", tmp_path) == 0
    assert s.p["electric_grid_line_frequency"] == 50 and s.restarts == 0


def test_no_settingsserver_no_file(tmp_path):
    m = load()
    s = Stack(-1, 60, settings=False)  # Monado's own IMU mode: Meta's stack is not running
    assert s.run(m, "50\n", tmp_path) == 0 and s.sets == [] and s.restarts == 0
    s = Stack(-1, 60, zone="America/New_York", cc="US")
    assert s.run(m, None, tmp_path) == 0  # no file yet: auto
    assert s.sets == [] and s.restarts == 0


def test_output_parsing():
    m = load()
    with patch.object(m, "prefs", return_value="[electric_grid_line_frequency : -1] retrieved successfully\n"):
        assert m.get("electric_grid_line_frequency") == -1
    with patch.object(m, "prefs", return_value="error\n"):
        assert m.get("electric_grid_line_frequency") is None
    with patch.object(m, "prefs", return_value="Set [electric_grid_line_frequency : 50] stored successfully\n"):
        assert m.put("electric_grid_line_frequency", 50)
