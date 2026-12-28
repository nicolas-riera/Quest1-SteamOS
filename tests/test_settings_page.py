"""The "Oculus Quest" page of SteamVR's settings: the driver's defaults, and the controls device/holo-steamvr.sh puts in
SteamVR's settings renderer (a made-up one here, in the shape of SteamVR 2.19.3's; nothing of Valve's)."""
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

DIR = "src/steamvr-quest1/quest1/resources/settings/"


def test_the_page_says_the_defaults(root):
    """Every toggle that names its default names the real one."""
    page = json.loads(Path(root, DIR, "quest1_settingsschema.json").read_text(encoding="utf-8"))
    defaults = json.loads(Path(root, DIR, "default.vrsettings").read_text(encoding="utf-8"))["driver_quest1"]
    said = {}
    for v in page["values"]:
        m = re.search(r"\b(on|off) by default", v.get("text", ""), re.I)
        if m and v.get("control") == "toggle" and v["name"].startswith("/settings/driver_quest1/"):
            said[v["name"].rsplit("/", 1)[1]] = m[1].lower() == "on"
    assert len(said) >= 3
    assert said == {k: defaults[k] for k in said}


def test_hands_are_on_by_default(root):
    """The owner, after a new installation: the hands work without going through the settings (2026-12-23)."""
    defaults = json.loads(Path(root, DIR, "default.vrsettings").read_text(encoding="utf-8"))["driver_quest1"]
    assert defaults["handTracking"] is True and defaults["handAutoSwitch"] is True


RENDERER = """function render(s,r){const M="label";let c=null;switch(r.control){case"segment":c=s.createElement("seg",{key:r.name});\
break;default:c=s.createElement("div",{key:r.name});break;case"label":c=s.createElement(M,Object.assign({key:r.name},r))}return c}"""
RENDERER_FILE = "resources/webinterface/dashboard/chunk~1.js"


# The page's groups, title by title. A new setting goes in one of them, here and on the page.
GROUPS = {
    "Controllers and hands": ["touchControllers", "ignoreSystemWhileMoving", "handTracking", "handAutoSwitch"],
    "Sound": ["chargeSound", "muteMicUnworn", "muteSoundUnworn"],
    "Picture": ["passthroughDepth", "passthroughDark", "reduceBlackSmear"],
    "Tracking": ["mainsFrequency", "clearSpatialAnchors"],
    "System": ["wakeOnPutOn", "logs"],
}


def test_every_setting_is_in_one_group(root):
    """The owner: there are many settings on the page, separate them (2026-12-23). A setting that is in no group here, in two, or
    under another title on the page fails."""
    values = json.loads(Path(root, DIR, "quest1_settingsschema.json").read_text(encoding="utf-8"))["values"]
    assert values[0]["control"] == "heading"
    shown = {}
    for v in values:
        if v["control"] == "heading":
            assert set(v) <= {"name", "control", "label", "first"}, "a title only, nothing under it"
            assert v["label"] not in shown and v.get("first", False) is (not shown)  # a line above each but the first
            group = shown[v["label"]] = []
        else:
            group.append(v["name"].rsplit("/", 1)[1])
    assert shown == GROUPS and list(shown) == list(GROUPS)
    names = [v["name"] for v in values]
    assert len(set(names)) == len(names) and all(n.startswith("/settings/driver_quest1/") for n in names)


def install_controls(root, steamvr, component=None):
    """The part of holo-steamvr.sh that edits SteamVR's files."""
    script = Path(root, "device/holo-steamvr.sh").read_text(encoding="utf-8")
    code = re.search(r"""^python3 - "\$R" "\$T" <<'PY'\n(.*?)^PY$""", script, re.S | re.M)[1]
    component = component or Path(root, "src/steamvr-quest1/touch_controllers.js")
    return subprocess.run([sys.executable, "-X", "utf8", "-c", code, str(steamvr), str(component)], capture_output=True, text=True)


@pytest.fixture
def steamvr(tmp_path):
    edited = "QUEST1_STEAMVR_COMPAT libquest1_texhold QUEST1_TRACKEDCAM_SHIM AudioServiceOutOfProcess"  # the other edits' marks: already made
    for name, text in {"bin/linuxarm64/vrcompositor-launcher.sh": edited, "bin/vrwebhelper/linuxarm64/vrwebhelper.sh": edited,
                       "resources/safe_mode_driver_whitelist.json": '{"drivers": ["quest1"]}', RENDERER_FILE: RENDERER}.items():
        p = tmp_path / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(text.encode())
    return tmp_path


def test_the_controls_the_page_asks_for_are_put_in(root, steamvr):
    page = json.loads(Path(root, DIR, "quest1_settingsschema.json").read_text(encoding="utf-8"))
    r = install_controls(root, steamvr)
    assert r.returncode == 0, r.stdout + r.stderr
    js = (steamvr / RENDERER_FILE).read_text(encoding="utf-8")
    ours = {v["control"] for v in page["values"]} - {"toggle", "select"}  # those two are SteamVR's
    assert ours == {"button", "heading", "touch_controllers"}
    assert all(js.count('case"%s":' % c) == 1 for c in ours)


def test_again_replaces_the_older_control(root, steamvr, tmp_path):
    old = tmp_path / "old.js"
    old.write_text("(React) => function Old() { return null; }\n", encoding="utf-8")
    assert install_controls(root, steamvr, old).returncode == 0
    assert "function Old" in (steamvr / RENDERER_FILE).read_text(encoding="utf-8")
    assert install_controls(root, steamvr).returncode == 0
    once = (steamvr / RENDERER_FILE).read_text(encoding="utf-8")
    assert "function Old" not in once and once.count("Quest1TouchControllers") == 1 and once.count("/*quest1 button*/") == 1
    r = install_controls(root, steamvr)
    assert "already done: the headings and the Touch controllers' list" in r.stdout
    assert (steamvr / RENDERER_FILE).read_text(encoding="utf-8") == once


def test_another_renderer_is_left_alone(root, steamvr):
    other = RENDERER.replace("Object.assign", "merge")
    (steamvr / RENDERER_FILE).write_bytes(other.encode())
    r = install_controls(root, steamvr)
    assert r.returncode and "nothing written" in r.stderr
    assert (steamvr / RENDERER_FILE).read_text(encoding="utf-8") == other


def test_the_touch_controllers_rows(root, steamvr):
    """touch_controllers.js by itself, then as holo-steamvr.sh puts it in a renderer. Needs Node.js; skipped without it."""
    node = shutil.which("node")
    if not node:
        pytest.skip("no Node.js")
    assert install_controls(root, steamvr).returncode == 0
    test = os.path.join(root, "src", "steamvr-quest1", "test_touch_controllers.js")
    for args in ([], [str(steamvr / RENDERER_FILE)]):
        r = subprocess.run([node, test, *args], capture_output=True, text=True, timeout=60)
        assert r.returncode == 0, r.stdout + r.stderr
