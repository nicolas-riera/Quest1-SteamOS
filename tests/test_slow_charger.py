"""A charger too slow for the headset: q1-battery (device/holo-battery.sh) says "Connected slow", Steam's own word for it
(its "!" on the battery). The rule is run here on made-up currents, one every 5 s; the whole script once."""
import os
import re
import subprocess
import sys
import time

import pytest

from conftest import ROOT
from test_battery_times import battery_script
from test_boot_units import sh_or_skip

DRAINS, GAINS = -300000, 800000  # battery/current_now in µA, negative: out of the battery (measured, 2026-12-25)


def rule():
    with open(os.path.join(ROOT, "device", "holo-battery.sh"), encoding="utf-8") as f:
        script = f.read()
    return re.search(r"(\t# A charger too slow.*?\n)\tput battery_percent", script, re.S).group(1)


def said(tmp_path, samples):
    """ac_status after each sample: (current_now, plugged in, kernel status, input_suspend)"""
    (tmp_path / "battery").mkdir(exist_ok=True)
    feed = "".join("%s %s %s %s\n" % (c, "Connected" if p else "Disconnected", st, sus) for c, p, st, sus in samples)
    script = ("P=.\nslow=0 avg=0 plugged=0 gain=0\n"
              "while read -r c ac status s; do\n"
              "echo \"$c\" >battery/current_now; echo \"$s\" >battery/input_suspend; st=$status\n"
              + rule() + "echo \"$ac\"\ndone\n")
    (tmp_path / "rule.sh").write_bytes(script.encode())
    out = subprocess.run([sh_or_skip(), "rule.sh"], cwd=tmp_path, input=feed.encode(), capture_output=True, check=True,
                         timeout=60).stdout.decode()
    return out.splitlines()


def run(current, n, plugged=True, status="Charging", suspend=0):
    return [(current, plugged, status, suspend)] * n


def test_a_minute_of_draining_with_a_charger_is_slow(tmp_path):
    ac = said(tmp_path, run(DRAINS, 30))
    assert ac[:11] == ["Connected"] * 11 and ac[11:] == ["Connected slow"] * 19


def test_a_charger_that_charges_is_not(tmp_path):
    assert set(said(tmp_path, run(GAINS, 100) + run(-20000, 100))) == {"Connected"}


def test_a_short_load_is_not(tmp_path):
    assert set(said(tmp_path, run(GAINS, 20) + run(DRAINS, 8) + run(GAINS, 20))) == {"Connected"}


def test_it_does_not_blink(tmp_path):
    """Steam opens a dialog each time the word appears: a pause in a game must not end it."""
    swing = (run(GAINS, 12) + run(DRAINS, 12)) * 10
    ac = said(tmp_path, run(DRAINS, 20) + swing + run(GAINS, 40) + run(DRAINS, 3))
    assert set(ac[11:]) == {"Connected slow"}


def test_it_ends_after_minutes_of_gaining_and_at_once_without_charger(tmp_path):
    ac = said(tmp_path, run(DRAINS, 20) + run(GAINS, 80))
    assert ac[20 + 55] == "Connected slow" and ac[-1] == "Connected"
    ac = said(tmp_path, run(DRAINS, 20) + run(DRAINS, 1, plugged=False, status="Discharging") + run(DRAINS, 5))
    assert ac[20:] == ["Disconnected"] + ["Connected"] * 5


@pytest.mark.parametrize("status,suspend", [("Full", 0), ("Discharging", 1)])
def test_a_full_battery_or_an_input_switched_off_is_not(tmp_path, status, suspend):
    assert set(said(tmp_path, run(DRAINS, 40, status=status, suspend=suspend))) == {"Connected"}


@pytest.mark.skipif(sys.platform == "win32", reason="a script for the headset's shell")
def test_steam_gets_the_time_left(tmp_path):
    script = battery_script(tmp_path, False)
    script.write_text(script.read_text().replace("sleep 0.2", "sleep 0.02"))
    (tmp_path / "battery" / "current_now").write_text("%d\n" % DRAINS)
    p = subprocess.Popen(["sh", str(script)])
    v = tmp_path / "v"

    def read(name):
        return (v / name).read_text().strip() if (v / name).exists() else ""

    def near():  # half of 3600 mAh at 300 mA; it is smoothed over time, so a slow machine is a second or two off
        left = read("secs_until_shutdown_request")
        return left.isdigit() and abs(int(left) - 21600) <= 60
    try:
        end = time.time() + 15
        while time.time() < end and not near():
            time.sleep(0.05)
        assert (read("ac_status"), read("battery_status"), read("secs_until_battery_full")) == (
            "Connected slow", "Discharging", "0")
        assert near(), read("secs_until_shutdown_request")
    finally:
        p.terminate()
        p.wait()
