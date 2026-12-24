"""The boot animation on the power LED (docs/power-led.md): the daemon run whole against fake files, started by
`q1-led bootanim`. The curve and the hand-over rules are in src/q1led/test_q1led_conf.c."""
import os
import subprocess
import sys
import time

import pytest

from conftest import ROOT


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="q1-led is a Linux program")
def test_daemon_plays_and_hands_back(tmp_path, build_native):
    with open(os.path.join(ROOT, "src", "q1led", "q1led.c"), encoding="utf-8") as f:
        source = f.read()
    # never the real LED, settings or /run
    for real, fake in (('"/sys/class/leds"', '"leds"'), ('"/sys/class/power_supply"', '"psy"'),
                       ('"/etc/quest1/led.conf"', '"led.conf"'), ('"/run/quest1-standby"', '"standby"'),
                       ('"/run/quest1-boot-anim"', '"boot-anim"')):
        assert real in source
        source = source.replace(real, fake)
    binary = build_native(source, lang="c", flags=["-std=gnu11", "-I", os.path.join(ROOT, "src", "q1led"), "-lm"])
    for ch in ("red", "green", "blue"):
        os.makedirs(tmp_path / "leds" / ch)
        (tmp_path / "leds" / ch / "trigger").write_text("")
        (tmp_path / "leds" / ch / "brightness").write_text("0")

    def led():
        return tuple((tmp_path / "leds" / ch / "brightness").read_text() for ch in ("red", "green", "blue"))

    def wait(cond, limit):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            if cond(led()):
                return True
            time.sleep(0.02)
        return False

    white = ("70", "70", "70")  # no battery files: 50 %, on battery
    daemon = subprocess.Popen([str(binary), "daemon"], cwd=tmp_path)
    try:
        assert wait(lambda v: v == white, 5)
        subprocess.run([str(binary), "bootanim"], cwd=tmp_path, check=True, timeout=5)
        # blue on the sound's peak. A plain file is not truncated by a shorter value as sysfs is: red's "0" over "70"
        # reads "00", but over "12" it reads "02" (under load the daemon steps less often: 4 failures of 8, 2026-12-24),
        # so only the first character counts: no other value begins with a 0. A longer value back over it reads right
        assert wait(lambda v: v[0][:1] == "0" and v[2][:1] not in ("", "0"), 4)
        assert wait(lambda v: v == white, 5)
    finally:
        daemon.terminate()
        daemon.wait(timeout=5)
