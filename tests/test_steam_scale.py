"""Steam's windows at a scale of 1 (docs/performance.md, 2026-12-26): SteamVR's dashboard is told how large their pixels are (holo-steamvr.sh), and
steam-q1 asks Steam for that scale only then: one without the other makes the bar and the menus a third smaller, or half as large again."""
import re
import subprocess
import sys
from pathlib import Path

import pytest

MARK = "/*quest1 scale 1*/"
SHIPPED = 'this.m_fVRGamepadUI_MetersPerPixel=null!==(r=i.m_fVRGamepadUI_MetersPerPixel)&&void 0!==r?r:.167/120*1.1;for(const e of x)'


def block(root):
    script = (Path(root) / "device/holo-steamvr.sh").read_text(encoding="utf-8")
    return next(b for b in re.findall(r"<<'PY'\n(.*?)\nPY\n", script, re.S) if MARK in b)


def run(root, steamvr):
    return subprocess.run([sys.executable, "-", str(steamvr)], input=block(root), capture_output=True, text=True, check=True)


def test_the_dashboard_knows_the_size_of_a_pixel_once(root, tmp_path):
    d = tmp_path / "resources/webinterface/dashboard"
    d.mkdir(parents=True)
    for name in ("systemui.js", "chunk~2e.js"):
        (d / name).write_text("a;" + SHIPPED, encoding="utf-8")
    (d / "other.js").write_text("w=.167/120*1.1", encoding="utf-8")  # another number of the same value
    for _ in range(2):  # the installation runs it again
        run(root, tmp_path)
        for name in ("systemui.js", "chunk~2e.js"):
            assert (d / name).read_text(encoding="utf-8") == "a;" + SHIPPED.replace(".167/120", MARK + ".167/80")
    assert (d / "other.js").read_text(encoding="utf-8") == "w=.167/120*1.1"


def test_another_steamvr_is_left_alone(root, tmp_path):
    d = tmp_path / "resources/webinterface/dashboard"
    d.mkdir(parents=True)
    (d / "systemui.js").write_text("m_fVRGamepadUI_MetersPerPixel=.2/120", encoding="utf-8")
    assert "Steam keeps its scale" in run(root, tmp_path).stderr
    assert (d / "systemui.js").read_text(encoding="utf-8") == "m_fVRGamepadUI_MetersPerPixel=.2/120"


@pytest.mark.skipif(sys.platform == "win32", reason="needs sh")
@pytest.mark.parametrize("known", [True, False])
def test_steam_is_asked_only_with_it(root, tmp_path, known):
    script = (Path(root) / "device/holo-steam-session.sh").read_text(encoding="utf-8")
    line = re.search(r"^grep .* -disablehighdpi$", script, re.M).group(0)
    d = tmp_path / "resources/webinterface/dashboard"
    d.mkdir(parents=True)
    (d / "systemui.js").write_text("a" + (MARK if known else "") + "b", encoding="utf-8")
    line = line.replace("/opt/steamvr", str(tmp_path))
    out = subprocess.run(["sh", "-c", line + '\necho "$@"', "sh", "-gamepadui"], capture_output=True, text=True, check=True).stdout
    assert out.split() == ["-gamepadui"] + ["-disablehighdpi"] * known
