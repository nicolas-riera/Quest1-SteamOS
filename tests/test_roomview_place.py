"""tools/headset-dev/roomview-place.py: the made-up head (what it says it does, and rates that are its own), and which regions are compared."""
import importlib.util
import math
from pathlib import Path

import pytest


@pytest.fixture
def tool(root):
    s = importlib.util.spec_from_file_location("roomview_place", Path(root) / "tools/headset-dev/roomview-place.py")
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


def test_the_head_turns_tilts_goes_aside_and_is_back_for_the_loop(tool):
    a = math.radians(tool.ANGLE)
    for t, want in ((0, (0, 0, 0)), (tool.YAW + 1, (a, 0, 0)), (tool.YAW + 4, (0, 0, 0)), (tool.TILT + 1, (0, a, 0)), (tool.ASIDE + 1, (0, 0, tool.FAR)),
                    (tool.TURNS - 0.1, (0, 0, 0)), (tool.SPAN, (0, 0, 0))):
        assert tool.head(t)[:3] == pytest.approx(want, abs=1e-9), t
    turning = [tool.head(tool.TURNS + 2 + i / 100) for i in range(1000)]
    assert max(x[0] for x in turning) == pytest.approx(math.radians(tool.SWING), rel=0.01)
    assert 70 < math.degrees(max(x[3] for x in turning)) < 90


def test_its_rates_are_those_of_its_places(tool):
    for i in range(int(tool.SPAN * 100)):
        t = i / 100 + 0.0031
        before, now, after = tool.head(t - 1e-5), tool.head(t), tool.head(t + 1e-5)
        for k in range(3):
            assert (after[k] - before[k]) / 2e-5 == pytest.approx(now[k + 3], abs=0.12), (t, k)


def test_the_lines_are_what_headplay_reads(tool, tmp_path):
    f = tmp_path / "head.txt"
    tool.motion(str(f))
    lines = f.read_text().splitlines()
    assert len(lines) == tool.SPAN * 500 + 1 and all(len(l.split()) == 14 for l in lines[::50])
    assert all(sum(float(v) ** 2 for v in l.split()[1:5]) == pytest.approx(1, abs=1e-5) for l in lines[::50])


def test_blocks_are_held_against_the_dashboard_where_both_move_alike(tool):
    kept = {(300, 200): (-80, 0), (300, 740): (-82, 1), (620, 740): (-79, 0)}
    assert tool.columns(kept, [(300, 200)], [(300, 740), (620, 740)], 0) == [(-80, -82)]  # a turn: the same column
    assert tool.columns(kept, [(300, 740)], [(620, 740)], 1) == [(1, 0)]                    # a tilt: the same row
