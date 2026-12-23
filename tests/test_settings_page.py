"""The "Oculus Quest" page of SteamVR's settings and the driver's defaults."""
import json
import re
from pathlib import Path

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
