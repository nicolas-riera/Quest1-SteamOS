"""tools/headset-dev/hzrates.py: what it makes of the signals it polls, when it refuses to start and what it shows (the panels
themselves are the headset's)."""
import importlib.util
import os
import random

import pytest

INFO = "pu_en=0\ndyn_fps_en=%d\nmin_fps=60\nmax_fps=%d\npanel_name=Dual Samsung video mode dsi panel\n"


@pytest.fixture
def tool(root):
    pytest.importorskip("fcntl")
    spec = importlib.util.spec_from_file_location("hzrates", os.path.join(root, "tools", "headset-dev", "hzrates.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_rate_and_phase_from_polled_timestamps(tool):
    rnd = random.Random(1)
    for hz in (72, 60, 80, 90, 104):
        real = 13924000 * 72 // hz
        vsync = [5 * 10**9 + i * real + rnd.randint(-20000, 20000) for i in range(900)]
        te = [v + 3000000 for v in vsync]
        # each is read several times; the script is not run for 60 ms now and then
        polled = [v for i, v in enumerate(vsync) if i % 100 > 5 for _ in range(4)]
        got = tool.periods(polled)
        assert abs(got[0] - 1e9 / real) < 0.03 and abs(got[1] - real) < 40000 and got[2] < 60000
        assert abs(tool.phase(te, vsync, got[1]) - 3.0) < 0.05
        assert tool.right(hz, got, tool.periods(te), 0)
        assert not tool.right(hz, got, tool.periods(te), 1)  # an underrun
        assert not tool.right(hz, got, None, 0)  # the panel gives no signal
        assert not tool.right({72: 80, 80: 90, 90: 104, 104: 60, 60: 72}[hz], got, tool.periods(te), 0)
    assert tool.periods([7] * 1000) is None  # a signal that stopped
    assert tool.phase([0], vsync, real) is None


def test_the_rates_as_monado_reads_them(tool):
    assert tool.rates(INFO % (1, 90) + "power_on_fps=104\n") == [72, 60, 80, 90, 104]
    assert tool.rates(INFO % (1, 90)) == [72, 60, 80, 90]
    assert tool.rates(INFO % (1, 72) + "power_on_fps=0\n") == [72, 60]  # AUO's
    assert tool.rates(INFO % (0, 72) + "power_on_fps=0\n") == [72]
    assert tool.rates("") == [72]


def test_underruns_of_both_panels(tool):
    stat = "mdp:\nintf3: play: 00000000 \tvsync: 00045940 \tunderrun: 00000003\nintf2: play: 0 \tvsync: 0 \tunderrun: 00000014\n"
    assert tool.underruns(stat) == 17


def test_not_while_somebody_else_has_the_panels(tool, tmp_path):
    """A frame committed while the panels are powered down wedges the display driver."""
    fd = tmp_path / "4711" / "fd"
    fd.mkdir(parents=True)
    (tmp_path / "4711" / "comm").write_text("monado-service\n")
    os.symlink("/dev/null", fd / "3")
    assert tool.holders(str(tmp_path)) == []
    os.symlink("/dev/fb0", fd / "4")
    assert tool.holders(str(tmp_path)) == ["monado-service (4711)"]


def test_the_picture(tool):
    rows = tool.picture(2880, 1600, 11520 + 64, (2, 1, 0))
    assert len(rows) == 1600 * (11520 + 64)
    eye = 1440 * 4
    for y in (0, 400, 800, 1200, 1599):
        row = rows[y * 11584:(y + 1) * 11584]
        assert row[:eye] == row[eye:2 * eye] and max(row[i] for i in range(0, eye) if i % 4 != 3) <= 124
    assert rows[400 * 11584:][:4] == bytes((0, 0, 90, 255))  # red, in a buffer of blue, green, red
