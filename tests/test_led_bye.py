"""The white fade while the headset restarts or shuts down (q1-led bye, docs/power-led.md). Run without a headset: the unit's
content, the program's behaviour against fake LED files, and the charger's exitrd holding it. What only the headset can
tell is what the LED shows at the very end."""
import os
import re
import shutil
import signal
import subprocess
import sys
import time

import pytest

from conftest import ROOT


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read()


def test_unit_runs_to_the_end():
    setup = read("device", "holo-battery.sh")
    unit = setup.split("quest1-led-bye.service <<'EOF'\n", 1)[1].split("\nEOF", 1)[0]
    lines = unit.splitlines()
    # starts with the first stop jobs, after the daemon is gone, and no shutdown stops it
    assert "DefaultDependencies=no" in lines
    assert "Conflicts=quest1-led.service" in lines and "After=quest1-led.service" in lines
    assert "shutdown.target" not in unit
    # root with argv[0] starting with '@': what systemd-shutdown's last kill spares
    assert "ExecStart=@/usr/local/sbin/q1-led @q1-led bye" in lines
    assert not re.search(r"^User=", unit, re.M)
    assert "SendSIGKILL=no" in lines
    assert re.findall(r"^WantedBy=(.+)$", unit, re.M) == ["poweroff.target reboot.target halt.target"]
    assert re.search(r"^systemctl enable .*\bquest1-led-bye\.service", setup, re.M)


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="q1-led is a Linux program")
def test_bye_fades_white_and_ignores_sigterm(tmp_path, build_native):
    source = read("src", "q1led", "q1led.c")
    # never the real LED, /run or kernel log
    for real, fake in (('"/sys/class/leds"', '"leds"'), ('"/run/q1-led-bye.pid"', '"bye.pid"'),
                       ('"/dev/kmsg"', '"kmsg"')):
        assert real in source
        source = source.replace(real, fake)
    binary = build_native(source, lang="c", flags=["-std=gnu11", "-I", os.path.join(ROOT, "src", "q1led"), "-lm"])
    for ch in ("red", "green", "blue"):
        os.makedirs(tmp_path / "leds" / ch)
        (tmp_path / "leds" / ch / "trigger").write_text("")
        (tmp_path / "leds" / ch / "brightness").write_text("0")
    (tmp_path / "kmsg").write_text("")
    p = subprocess.Popen(["@q1-led", "bye"], executable=str(binary), cwd=tmp_path)
    try:
        def values():
            seen = []
            for _ in range(20):
                time.sleep(0.05)
                v = [(tmp_path / "leds" / ch / "brightness").read_text() for ch in ("red", "green", "blue")]
                seen.append(v)
            return seen

        before = values()
        assert int((tmp_path / "bye.pid").read_text()) == p.pid
        p.send_signal(signal.SIGTERM)
        after = values()
        assert p.poll() is None
        for seen in (before, after):
            assert len({v[0] for v in seen}) > 3, seen  # it moves
            assert sum(v[0] == v[1] == v[2] for v in seen) > len(seen) // 2, seen  # white (three writes, three reads)
        assert "q1-led: bye 0 s" in (tmp_path / "kmsg").read_text()
        assert (tmp_path / "leds/red/trigger").read_text() == "none"
    finally:
        p.kill()
        p.wait()


@pytest.mark.parametrize("pid", [True, False], ids=["fading", "no fade"])
def test_charger_holds_the_fade(tmp_path, pid):
    # in charger mode the LED shows the charge: the fade stops meanwhile, and goes on if the charger gives up
    sh = shutil.which("sh")
    if not sh:
        pytest.skip("no sh on this machine")
    script = read("device", "q1-charge-poweroff.sh")
    body = script.split('exec >/dev/kmsg 2>&1\n', 1)[1]
    body = body.replace('/bin/busybox', 'fake_busybox').replace('/bin/q1charger', 'fake_charger')
    body = body.replace('/sys/devices/system/cpu/cpufreq/', './').replace('/run/q1-led-bye.pid', './bye.pid')
    body = body.replace('/sys/class/hwmon/', './')
    assert "/bin/" not in body and "/sys/" not in body and "/run/" not in body
    mocks = """
fake_busybox() { echo "$*" >> calls; case "$1" in poweroff) exit 0 ;; esac; }
fake_charger() { echo charger >> calls; return 1; }
kill() { echo "kill $*" >> calls; }
"""
    if pid:
        (tmp_path / "bye.pid").write_bytes(b"4242\n")
    subprocess.run([sh, "-c", mocks + body, "shutdown", "poweroff"], check=True, cwd=tmp_path, timeout=5)
    calls = [c for c in (tmp_path / "calls").read_text().splitlines() if c.split()[0] in ("kill", "charger")]
    assert calls == (["kill -STOP 4242", "charger", "kill -CONT 4242"] if pid else ["charger"])
