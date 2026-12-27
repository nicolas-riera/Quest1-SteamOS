"""The input profiles and the bindings the SteamVR driver brings (src/steamvr-quest1/quest1/resources/input)."""
import json
import os
import re

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INPUT = os.path.join(ROOT, "src", "steamvr-quest1", "quest1", "resources", "input")
PROFILES = sorted(f for f in os.listdir(INPUT) if f.endswith("_profile.json"))


def read(name):
    with open(os.path.join(INPUT, name), encoding="utf-8") as f:
        return json.load(f)


def source(name):
    with open(os.path.join(ROOT, "src", "steamvr-quest1", name), encoding="utf-8") as f:
        return f.read()


def test_the_headset_has_a_profile():
    """Without one no binding is ever found for the headset in an app that names none for it."""
    assert "quest1_hmd_profile.json" in PROFILES
    assert 'Prop_InputProfilePath_String, "{quest1}/input/quest1_hmd_profile.json"' in source("driver_quest1_hmd.cpp")


@pytest.mark.parametrize("name", PROFILES)
def test_steams_client_finds_a_binding(name):
    """A device that Steam's client has no binding for made SteamVR open its bindings page, hidden, at each start: 240 MB."""
    profile = read(name)
    given = {b["app_key"]: b["binding_url"] for b in profile["default_bindings"]}
    assert {"openvr.component.vrcompositor", "steam.client"} <= set(given)
    assert profile["should_show_binding_errors"] is False
    for app, url in given.items():
        binding = read(url)
        assert binding["app_key"] == app
        assert binding["controller_type"] == profile["controller_type"]
    # nothing is bound: Steam's one action is a vibration, which the Steam Frame has not either
    assert read(given["steam.client"])["bindings"] == {"/actions/haptics": {"haptics": []}}


def test_the_touch_controllers_binding_is_selected():
    """SteamVR has a profile of its own for oculus_touch and reads that one's defaults: ours are chosen by a setting."""
    rows = re.findall(r'\{"([a-z.]+)", "oculus_touch_250820_CurrentURL_(\w+)",\s*"([\w.]+)"', source("driver_quest1.cpp"))
    chosen = {app: (kind, name) for app, kind, name in rows}
    assert chosen["steam.client"] == ("steamvrinput", "quest1_touch_steam_bindings.json")
    for app, (_, name) in chosen.items():
        assert read(name)["app_key"] == app
