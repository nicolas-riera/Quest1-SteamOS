"""quest1-log (device/q1-log.py): one switch for our logs (#116).

No headset: the setting file and systemd's drop-in folder are replaced by temporary ones, and systemctl is not run.
The layer's side (its file capped, nothing logged when off) is src/vklayer-steamvr/test_logcap.c; what only the
headset shows (the services silent in the journal after a reboot) is in docs/rootfs-build.md, "Logs".
"""
import importlib.util
from pathlib import Path
from unittest.mock import patch

import pytest

from conftest import ROOT

SOURCE = Path(ROOT) / "device" / "q1-log.py"


@pytest.fixture
def m(tmp_path):
    spec = importlib.util.spec_from_file_location("q1_log", SOURCE)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    mod.CONF = str(tmp_path / "etc" / "quest1" / "log.conf")
    mod.UNITS_DIR = str(tmp_path / "units")
    with patch.object(mod.subprocess, "run") as run:
        mod.run = run
        yield mod


def dropins(m):
    return sorted(p.parent.name for p in Path(m.UNITS_DIR).glob(f"*/{m.DROPIN}"))


def test_default_is_on_and_writes_nothing(m):
    assert m.read_state() == "on"
    assert m.main(["quest1-log", "apply"]) == 0
    assert Path(m.CONF).read_text().strip().endswith("log=on")
    assert dropins(m) == []


def test_off_then_on(m, capsys):
    (Path(m.UNITS_DIR) / "monado.service.d").mkdir(parents=True)
    (Path(m.UNITS_DIR) / "monado.service.d" / "10-other.conf").write_text("[Service]\n")  # someone else's
    assert m.main(["quest1-log", "off"]) == 0
    assert m.read_state() == "off"
    assert dropins(m) == sorted(u + ".d" for u in m.UNITS)
    text = (Path(m.UNITS_DIR) / "steam.service.d" / m.DROPIN).read_text()
    assert "LogLevelMax=notice" in text
    assert m.main(["quest1-log", "on"]) == 0
    assert m.read_state() == "on" and dropins(m) == []
    assert (Path(m.UNITS_DIR) / "monado.service.d" / "10-other.conf").exists()  # left alone
    assert not (Path(m.UNITS_DIR) / "steam.service.d").exists()  # ours, emptied: gone


def test_apply_keeps_the_setting_and_is_idempotent(m):
    m.main(["quest1-log", "off"])
    assert m.apply("off") is False  # nothing to write again
    Path(m.CONF).unlink()
    Path(m.CONF).write_text("log = off  # set by hand\n")
    m.main(["quest1-log", "apply"])
    assert m.read_state() == "off" and len(dropins(m)) == len(m.UNITS)


def test_ovrstub_never_switched(m):
    # holo-android-tracking.sh waits for a line of android-ovrstub's journal output
    assert "android-ovrstub.service" not in m.UNITS
    tracking = (Path(ROOT) / "device" / "holo-android-tracking.sh").read_text(encoding="utf-8")
    import re
    for unit in re.findall(r"journalctl -u (\S+)", tracking):
        assert unit + ".service" not in m.UNITS and unit not in m.UNITS


@pytest.mark.parametrize("text,state", [
    ("log=off\n", "off"), ("  log = off\r\n", "off"), ("log=on\n", "on"), ("log=offline\n", "on"),
    ("# log=off\n", "on"), ("logx=off\n", "on"), ("log=off\nlog=on\n", "on"), ("", "on"),
])
def test_reads_like_the_layer(m, text, state):
    # the same answers as q1_log_enabled in src/vklayer-steamvr/quest1_logcap.h (test_logcap.c)
    Path(m.CONF).parent.mkdir(parents=True, exist_ok=True)
    Path(m.CONF).write_text(text)
    assert m.read_state() == state


def test_installed_by_the_image():
    install = (Path(ROOT) / "device" / "install-image.sh").read_text(encoding="utf-8")
    assert "sh holo-logs.sh install" in install
