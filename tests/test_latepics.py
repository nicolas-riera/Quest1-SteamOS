"""tools/headset-dev/latepics.py: how the pictures of a stream shown again are counted, by length."""
import importlib.util
from pathlib import Path

from conftest import ROOT

spec = importlib.util.spec_from_file_location("latepics", Path(ROOT) / "tools" / "headset-dev" / "latepics.py")
latepics = importlib.util.module_from_spec(spec)
spec.loader.exec_module(latepics)


def test_runs_by_length_across_two_takes():
    r = latepics.Runs()
    for f in (0, 1, 1, 2, 3, 3, 3, 4):
        r.add(f)
    assert r.take() == (8, {1: 1, 2: 1})
    for f in (4, 4, 5, 6):  # a run that began before the last take counts whole, once
        r.add(f)
    assert r.take() == (4, {2: 1})


def test_text_counts_periods():
    t = latepics.text(60, [60, 61, 62], 4300, {1: 3, 2: 1}, 0)
    assert "late    5 (5.0 a minute): 1:3 2:1" in t and " 61.0 ms" in t
