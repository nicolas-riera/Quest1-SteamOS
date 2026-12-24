"""tools/headset-dev/vrsettings.py and vrfilter.js: the settings pages' bench (issue: VR Settings slow)."""
import importlib.util
import json
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HERE = os.path.join(ROOT, "tools/headset-dev")
spec = importlib.util.spec_from_file_location("vrsettings", os.path.join(HERE, "vrsettings.py"))
vrsettings = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vrsettings)


def test_filter():
    node = shutil.which("node")
    if not node:
        pytest.skip("no node")
    r = subprocess.run([node, os.path.join(HERE, "test_vrfilter.js")], capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr


def message(components, device="/user/hand/left"):
    return json.dumps({"type": "update_component_states", "device": device, "components": components})


def test_unchanged_values_counted():
    frames = [(0, message({"a": 0, "b": True})), (1, message({"a": 0, "b": False})),
              (2, message({"a": 0}, "/user/hand/right")), (3, "something else")]
    assert vrsettings.component_stats(frames) == (3, 5, 1)


def test_paints_and_latency():
    events = [{"name": "OnPaint", "ph": "B", "ts": 1_100_000, "pid": 1, "tid": 1},
              {"name": "OnPaint", "ph": "E", "ts": 1_140_000, "pid": 1, "tid": 1},
              {"name": "OnPaint", "ph": "X", "ts": 2_000_000, "dur": 20_000, "pid": 1, "tid": 1},
              {"name": "other", "ph": "X", "ts": 1_000_000, "dur": 1}]
    paints = vrsettings.durations(events, "OnPaint")
    assert paints == [(1.1, 40.0), (2.0, 20.0)]
    got = vrsettings.latencies([1.0, 1.9, 2.5], paints)
    assert [round(x) for x in got] == [140, 120]  # none after the last input


def test_clicks_and_their_pictures():
    paints = [(1.02, 10.0), (1.10, 30.0), (1.20, 10.0), (1.60, 10.0), (2.05, 5.0)]
    got = vrsettings.answers([1.0, 2.0, 3.0], paints)
    # the paint at 1.60 came after a pause: something else's; the last click had none
    assert [(round(a), round(b)) for a, b in got] == [(30, 210), (55, 55)]
    assert vrsettings.answers([1.0, 1.05], paints)[0][1] == pytest.approx(30)  # the next click ends it


def test_paints_of_both_ways_of_drawing():
    events = [{"name": "CefRenderWidgetHostViewOSR::OnAcceleratedPaint", "ph": "X", "ts": 1_000_000, "dur": 2_000},
              {"name": "CefRenderWidgetHostViewOSR::OnPaint", "ph": "X", "ts": 2_000_000, "dur": 1_000}]
    assert vrsettings.durations(events, vrsettings.PAINTS) == [(1.0, 2.0), (2.0, 1.0)]


def test_roles_and_cpu():
    assert vrsettings.role("vrwebhelper", {"VizCompositorTh"}) == "compositor"
    assert vrsettings.role("vrwebhelper", {"Compositor", "Media"}) == "renderer"
    assert vrsettings.role("vrwebhelper", {"VRWebHelperFram", "CompositorTileW"}) == "browser"
    assert vrsettings.role("vrserver", set()) == "vrserver"
    before = {"5": ("renderer", "5", 0, 0), "6": ("renderer", "idle", 0, 0)}
    after = {"5": ("renderer", "5", 500_000_000, 100_000_000), "6": ("renderer", "idle", 1, 0),
             "7": ("renderer", "new", 9, 9)}
    assert vrsettings.cpu_table(before, after, 1.0) == [("renderer", "main", 50.0, 10.0)]
    assert vrsettings.cpu_table(before, after, 1.0, 60) == []
    assert vrsettings.role_totals(before, after, 1.0)["renderer"] == pytest.approx(50.0, abs=0.01)
