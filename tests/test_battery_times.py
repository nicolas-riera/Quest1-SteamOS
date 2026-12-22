"""The battery's times for Steam (device/holo-battery.sh, q1-battery) are UPower's while it runs."""
import os
import re
import subprocess
import sys
import time

import pytest

from conftest import ROOT


@pytest.mark.skipif(sys.platform == "win32", reason="a script for the headset's shell")
@pytest.mark.parametrize("runs", [True, False])
def test_upowers_time_to_full_reaches_steam(tmp_path, runs):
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
                      .replace("/run/systemd/units/invocation:upower.service", str(tmp_path / "upower"))
                      .replace("sleep 5", "sleep 0.2"))
    p = subprocess.Popen(["sh", str(script)])
    try:
        time.sleep(1.5)
        assert p.poll() is None
    finally:
        p.terminate()
        p.wait()
    assert int((tmp_path / "v" / "secs_until_battery_full").read_text()) == (5400 if runs else 0)
    assert int((tmp_path / "v" / "secs_until_shutdown_request").read_text()) == 7200  # 1800 mAh at 900 mA
