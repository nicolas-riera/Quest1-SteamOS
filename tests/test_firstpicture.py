"""tools/headset-dev/firstpicture.py: when a stream's pictures began for good, and the steps before it."""
import importlib
from pathlib import Path

import pytest


@pytest.fixture
def fp(root, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(root) / "tools/headset-dev"))
    return importlib.import_module("firstpicture")


def at(a, b, hz=100):
    return [a + i / hz for i in range(int((b - a) * hz))]


def test_a_picture_that_does_not_stay_is_not_the_start(fp):
    # the start of 20:30 on 2026-12-25: a frame at 1.9 s, then none until 5.5 s
    assert fp.stays([1.89, 1.90] + at(5.49, 9), 9) == 5.49
    assert fp.stays(at(3, 6), 6) == 3
    # too early to say, and none at all
    assert fp.stays(at(3, 4), 4) is None
    assert fp.stays([], 9) is None
    # one that stops a second later
    assert fp.stays(at(2, 3) + at(6, 9), 9) == 6


def test_the_steps_of_a_start(fp):
    lines = [(10.0, "vrlink: views for vrcompositor in x: ok"), (10.7, "decoder: bitstream: HEVC, 16 buffers of 2048 kB"), (12.0, "vrlink: reset request 1 after video message 9"),
             (12.4, "decoder: the stream's first sequence: insufficient, 1024x4096"), (12.5, "decoder: first frame, 1400 ms after the first packet"),
             (12.6, "decoder: bitstream: HEVC, 16 buffers of 2048 kB"), (13.0, "vrlink: reset request 7 after video message 40"), (13.8, "decoder: first frame, 1200 ms after the first packet")]
    s = fp.steps(lines)
    assert s["packet"] == pytest.approx(1.1) and s["decoded"] == pytest.approx(2.5)
    assert (s["requests"], s["decoders"], s["made again"]) == (7, 2, 1)
    assert fp.steps(lines[1:]) is None
