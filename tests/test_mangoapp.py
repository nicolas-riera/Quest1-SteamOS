"""The Steam Frame's performance overlay (src/q1perfhud/mangoapp.h): the kernel's files that q1-perfhud writes for it."""
import os
import re
import subprocess
import sys

import pytest

from conftest import ROOT


def script():
    with open(os.path.join(ROOT, "device", "holo-frame-perf.sh"), encoding="utf-8") as f:
        text = f.read()
    return text, re.search(r"^cat > /usr/local/sbin/q1-mangoapp-sys <<'EOF'\n(.*?)^EOF$", text, re.M | re.S).group(1)


@pytest.mark.skipif(sys.platform == "win32", reason="a shell script with links")
def test_the_chip_as_an_amd_one(tmp_path):
    """What mangoapp reads is where q1-perfhud writes, the rest of /sys/class is there, and nothing at all without mangoapp."""
    real, d, app = tmp_path / "class", tmp_path / "run", tmp_path / "mangoapp"
    for n in ("kgsl/kgsl-3d0", "power_supply/battery", "power_supply/usb", "thermal/thermal_zone7", "hwmon/hwmon3"):
        (real / n).mkdir(parents=True)
    (real / "power_supply/battery/type").write_text("Battery\n")
    env = dict(os.environ, SYS=str(real), APP=str(app))
    run = lambda: subprocess.run(["sh", "-c", script()[1], "x", str(d)], env=env, check=True)  # noqa: E731
    run()
    assert not d.exists()
    app.write_text("")
    app.chmod(0o755)
    for _ in range(2):  # (a restart finds the ones before)
        run()
        c, node = d / "class", d / "class/drm/renderD128/device"
        assert sorted(p.name for p in c.iterdir()) == ["drm", "hwmon", "kgsl", "power_supply", "thermal"]
        assert [p.name for p in (c / "power_supply").iterdir()] == ["battery"] and [p.name for p in (c / "thermal").iterdir()] == ["thermal_zone0"]
        # MangoHud's gpu.cpp: the driver and the bus are links' names, and so is the address that it looks for on the bus
        assert os.path.basename(os.readlink(node / "driver")) == "amdgpu" and os.path.basename(os.path.realpath(node / "subsystem")) == "pci"
        assert os.listdir(d / "pci") == [os.path.basename(os.readlink(node))] and (node / "vendor").read_text() == "0x1002\n"
        with open(os.path.join(ROOT, "src", "q1perfhud", "q1perfhud.cpp"), encoding="utf-8") as f:
            told = re.findall(r'MangoApp::Tell\("([^"]+)"', f.read())
        assert len(told) == 5
        for n in told:
            (d / n).write_text("41\n")
        assert (c / "thermal/thermal_zone0/temp").read_text() == "41\n" and (node / "hwmon/hwmon0/temp1_input").read_text() == "41\n"


def test_the_unit_shows_them():
    text, _ = script()
    unit = re.search(r"q1-perfhud.service <<'EOF'\n(.*?)^EOF$", text, re.M | re.S).group(1)
    assert "ExecStartPre=+/usr/local/sbin/q1-mangoapp-sys\n" in unit
    # "-": without them (no mangoapp yet) it still starts, and draws its own numbers
    assert "BindPaths=-/run/q1-mangoapp/class:/sys/class -/run/q1-mangoapp/pci:/sys/bus/pci/devices\n" in unit
