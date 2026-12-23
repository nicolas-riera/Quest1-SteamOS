"""tools/headset-dev/uibench.py: what an input changed, told from what the page repeats by itself."""
import importlib.util
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
spec = importlib.util.spec_from_file_location("uibench", os.path.join(ROOT, "tools/headset-dev/uibench.py"))
uibench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(uibench)


def test_what_it_needs_is_in_the_repository():
    # 2026-12-23: it was committed without cdplib.py, which was on the development headset only
    here = os.path.join(ROOT, "tools/headset-dev")
    for name in ("cdplib.py", "popuplat.py"):
        assert os.path.exists(os.path.join(here, name)), name
    src = open(os.path.join(here, "cdplib.py"), encoding="utf-8").read()
    assert "def pages(" in src and "class WS" in src


def line(t, cells, tex=7):
    """A line of the probe: a frame uploaded at t (1 ms) whose cells hold these values, 0 elsewhere"""
    return "%.2f %.2f %d 1920 1080 %s" % (t - 1, t, tex, "".join("%04x" % cells.get(i, 0) for i in range(uibench.CELLS)))


def test_first_and_last_change():
    # cells 100-102 pulse before the input and long after it; the input at 1000 changes cells 5-9 at 1080 and 1200
    lines, pulse = [], 0
    for t in range(0, 5000, 40):
        pulse += 1
        cells = {i: pulse for i in range(100, 103)}
        if t >= 1080:
            cells.update({i: 1 for i in range(5, 10)})
        if t >= 1200:
            cells.update({i: 2 for i in range(5, 10)})
        lines.append(line(t, cells))
    first, last, frames, gap, total = uibench.answer(uibench.changes(uibench.parse(lines)), 1000)
    assert (first, last, frames, gap, total) == (80, 200, 2, 40, 4)


def test_only_the_pulse():
    lines = [line(t, {100: t, 101: t, 102: t}) for t in range(0, 5000, 40)]
    assert uibench.answer(uibench.changes(uibench.parse(lines)), 1000) is None


def test_another_texture_and_a_broken_line():
    # a popup's own texture, first seen after the input: all of it is new; a line cut short is left out
    lines = [line(500, {1: 1}), line(900, {1: 1}), line(1300, {3: 1}, tex=9), "1301 1302 9 19"]
    got = uibench.answer(uibench.changes(uibench.parse(lines)), 1000)
    assert got[:3] == (300, 300, 1)
