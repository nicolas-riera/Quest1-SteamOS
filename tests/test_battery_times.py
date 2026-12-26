"""The battery's times for Steam (device/holo-battery.sh, q1-battery) are UPower's while it runs."""
import os
import re
import subprocess
import sys
import time

import pytest

from conftest import ROOT


def battery_script(tmp_path, runs):
    with open(os.path.join(ROOT, "device", "holo-battery.sh"), encoding="utf-8") as f:
        body = re.search(r"q1-battery <<'EOF'\n(.*?)\nEOF\n", f.read(), re.S).group(1)
    for d in ("battery", "usb", "dc"):
        (tmp_path / d).mkdir()
    for name, value in dict(capacity=50, status="Charging", charge_full=3600000, current_now=900000).items():
        (tmp_path / "battery" / name).write_text("%s\n" % value)
    (tmp_path / "usb" / "online").write_text("1\n")
    (tmp_path / "dc" / "online").write_text("0\n")
    if runs:  # as systemd does: a link whose target is the invocation's ID, no file
        os.symlink("0123456789abcdef0123456789abcdef", tmp_path / "upower")
    script = tmp_path / "q1-battery"
    script.write_text("busctl() { printf 'x 5400\\nx 0\\n'; }\n" + body
                      .replace("/sys/class/power_supply", str(tmp_path)).replace("/run/vpower", str(tmp_path / "v"))
                      .replace("/var/log/quest1-power.log", str(tmp_path / "power.log"))
                      .replace("/run/systemd/units/invocation:upower.service", str(tmp_path / "upower"))
                      .replace("sleep 5", "sleep 0.2"))
    return script


@pytest.mark.skipif(sys.platform == "win32", reason="a script for the headset's shell")
@pytest.mark.parametrize("runs", [True, False])
def test_upowers_time_to_full_reaches_steam(tmp_path, runs):
    p = subprocess.Popen(["sh", str(battery_script(tmp_path, runs))])
    try:
        time.sleep(1.5)
        assert p.poll() is None
    finally:
        p.terminate()
        p.wait()
    assert int((tmp_path / "v" / "secs_until_battery_full").read_text()) == (5400 if runs else 0)
    assert int((tmp_path / "v" / "secs_until_shutdown_request").read_text()) == 7200  # 1800 mAh at 900 mA


@pytest.mark.skipif(sys.platform == "win32", reason="a script for the headset's shell")
@pytest.mark.parametrize("name", ["current_now", "charge_full"])
def test_a_read_that_fails_does_not_end_it(tmp_path, name):
    """The kernel can refuse one read of the battery's (a suspend on its way): the shell stopped at the division by nothing, and
    Steam showed the level of that moment until a restart. In bash as on the headset, and in the PC's sh."""
    script = battery_script(tmp_path, False)
    value = tmp_path / "battery" / name
    was = value.read_text()
    p = subprocess.Popen(["sh", str(script)])
    said = tmp_path / "v" / "secs_until_shutdown_request"
    level = tmp_path / "v" / "battery_percent"

    def wait(what):
        end = time.time() + 10
        while time.time() < end and not what():
            time.sleep(0.05)
        assert what() and p.poll() is None
    try:
        wait(lambda: said.exists() and said.read_text() == "7200\n")
        value.write_text("")  # (a read of nothing fails as one the kernel refuses)
        (tmp_path / "battery" / "capacity").write_text("49\n")
        wait(lambda: level.read_text() == "49\n")
        time.sleep(0.5)
        assert p.poll() is None and said.read_text() == "7200\n"
        value.write_text(was)
        (tmp_path / "battery" / "capacity").write_text("25\n")
        wait(lambda: said.read_text() == "3600\n")
    finally:
        p.terminate()
        p.wait()


def test_it_is_started_again():
    with open(os.path.join(ROOT, "device", "holo-battery.sh"), encoding="utf-8") as f:
        unit = re.search(r"quest1-battery\.service <<'EOF'\n(.*?)\nEOF\n", f.read(), re.S).group(1)
    assert "\nRestart=on-failure\n" in unit


@pytest.mark.skipif(sys.platform == "win32", reason="a script for the headset's shell")
def test_the_charger_goes(tmp_path):
    """A tester's headset went off as it was unplugged, twice, at 62 %. An estimate far under what the charge can last never reaches Steam, which switches
    the headset off by it, and what the battery said then is on the disk."""
    script = battery_script(tmp_path, True)
    script.write_text(script.read_text().replace("x 5400\\nx 0", "x 0\\nx 3"))  # (UPower: empty in 3 s)
    p = subprocess.Popen(["sh", str(script)])
    said, log = tmp_path / "v" / "secs_until_shutdown_request", tmp_path / "power.log"

    def wait(what):
        end = time.time() + 10
        while time.time() < end and not what():
            time.sleep(0.05)
        assert what() and p.poll() is None
    try:
        wait(lambda: log.exists() and log.read_text().count("usb/dc 10, Charging, 50 %") == 4)
        (tmp_path / "battery" / "status").write_text("Discharging\n")
        (tmp_path / "usb" / "online").write_text("0\n")
        wait(lambda: log.read_text().count("usb/dc 00, Discharging, 50 %") == 4)
        assert said.read_text() == "1500\n" and "(UPower 3)" in log.read_text()
        time.sleep(0.6)
        assert log.read_text().count("\n") == 8
    finally:
        p.terminate()
        p.wait()
