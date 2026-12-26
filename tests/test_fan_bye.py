"""A hot headset that powers off keeps its fan at full speed (q1-fan-bye, docs/performance.md). Run without a headset:
the script against fake sysfs zones, its unit, the kernel patch that holds the speed, and the charger's exitrd giving the
fan back. What only the headset can tell is that the fan turns at full speed until the power goes."""
import os
import re
import shutil
import subprocess

import pytest

from conftest import ROOT


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read()


def put(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode())


def run(tmp_path, zones, attribute=True):
    sh = shutil.which("sh")
    if not sh:
        pytest.skip("no sh on this machine")
    script = read("device", "q1-fan-bye.sh")
    for real, fake in (("/sys/class/thermal/", "thermal/"), ("/sys/class/hwmon/", "hwmon/")):
        assert real in script
        script = script.replace(real, fake)
    assert "/sys/" not in script
    for n, (kind, temp) in enumerate(zones):
        put(tmp_path / f"thermal/thermal_zone{n}/type", kind + "\n")
        if temp is None:  # a zone that cannot be read
            (tmp_path / f"thermal/thermal_zone{n}/temp").mkdir()
        else:
            put(tmp_path / f"thermal/thermal_zone{n}/temp", f"{temp}\n")
    put(tmp_path / "hwmon/hwmon0/name", "other\n")
    if attribute:
        put(tmp_path / "hwmon/hwmon1/full", "0\n")
    p = subprocess.run([sh, "-c", script], cwd=tmp_path, capture_output=True, text=True, timeout=10)
    assert p.returncode == 0 and not p.stderr, p.stderr
    full = (tmp_path / "hwmon/hwmon1/full").read_text().strip() if attribute else None
    return full, p.stdout


@pytest.mark.parametrize("zones, hot", [
    ([("tsens_tz_sensor1", 560), ("battery", 30000)], False),
    ([("tsens_tz_sensor1", 649), ("battery", 37999)], False),
    ([("tsens_tz_sensor1", 500), ("tsens_tz_sensor7", 650), ("battery", 30000)], True),
    ([("tsens_tz_sensor1", 500), ("battery", 38000)], True),
    # zones of other kinds and units, and values no sensor gives, do not count
    ([("pm8998_tz", 90000), ("tsens_tz_sensor1", 6500), ("battery", -100)], False),
    ([("tsens_tz_sensor1", None), ("tsens_tz_sensor2", 800)], True),
], ids=["idle", "just under", "SoC", "battery", "others", "unreadable zone"])
def test_fan_full_only_when_hot(tmp_path, zones, hot):
    full, out = run(tmp_path, zones)
    assert full == ("1" if hot else "0")
    assert ("full speed" in out) == hot


def test_older_kernel(tmp_path):
    full, out = run(tmp_path, [("tsens_tz_sensor1", 800)], attribute=False)
    assert "cannot hold the fan" in out


def test_unit_at_power_off_only():
    setup = read("device", "holo-battery.sh")
    unit = setup.split("quest1-fan-bye.service <<'EOF'\n", 1)[1].split("\nEOF", 1)[0]
    lines = unit.splitlines()
    assert "DefaultDependencies=no" in lines and "Type=oneshot" in lines and "TimeoutStartSec=5s" in lines
    assert re.findall(r"^WantedBy=(.+)$", unit, re.M) == ["poweroff.target"]  # no restart, no sleep
    assert not re.search(r"^(Before|Requires|RequiredBy)=", unit, re.M)  # nothing waits for it
    assert re.search(r"^systemctl enable quest1-fan-bye\.service$", setup, re.M)


def test_kernel_holds_the_speed():
    build = read("tools", "build-boot.sh")
    assert build.index('kernel/fan-standby.patch"') < build.index('kernel/fan-full.patch"')
    patch = read("kernel", "fan-full.patch")
    assert "+static DEVICE_ATTR(full," in patch
    assert "+	if (fan_state == FAN_STATE_TRIP || ctx->full) {" in patch  # the poll keeps it
    assert "+			if (!ctx->full)\n+				fan_set_pwm_locked(ctx, 0);" in patch  # panels off too


def test_the_panels_power_does_not_stop_the_fan():
    """kernel/fan-panels.patch: heard on 2026-12-26 at each refresh rate change and restart: off, then on again at the next poll."""
    build = read("tools", "build-boot.sh")
    assert build.index('kernel/fan-full.patch"') < build.index('kernel/fan-panels.patch"')
    patch = read("kernel", "fan-panels.patch")
    assert "-				fan_set_pwm_locked(ctx, 0);" in patch
    assert not re.search(r"^\+.*fan_set_pwm_locked\(ctx, 0\)", patch, re.M)
    # a headset that sleeps still stops it, and the poll runs with the panels off
    assert "+		want = 0; /* asleep and cool" in read("kernel", "fan-standby.patch")


def test_charger_gives_the_fan_back():
    script = read("device", "q1-charge-poweroff.sh")
    assert script.index('echo 0 > "$full"') < script.index("/bin/q1charger --handoff")
