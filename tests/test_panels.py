"""tools/headset-dev/panels.py (the keyboard's and the dashboard's bench), and what it shares with vrsettings.py."""
import importlib
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HERE = os.path.join(ROOT, "tools/headset-dev")


@pytest.fixture(scope="module")
def bench():
    """The two modules, without leaving their folder in sys.path: it holds a dis.py that hides Python's."""
    sys.path.insert(0, HERE)
    try:
        return importlib.import_module("panels"), importlib.import_module("vrsettings")
    finally:
        sys.path.remove(HERE)


def test_a_key(bench):
    # pressed at 10 s, 30 ms of script, its frame begun at 10.035 and painted from 10.050 to 10.060; released at 10.1,
    # the letter in the field at 10.142. The paint at 10.02 is another page's: it began before the key's frame.
    events = [("press", 10.0, 0), ("release", 10.1, 0), ("drawn", 10.035, 0), ("handled", 10.000001, 30.0),
              ("press", 11.0, 0), ("drawn", 11.2, 0), ("release", 11.1, 0)]
    first, second = bench[0].keys(events, [10.142, 14.0], [(10.02, 5.0), (10.05, 10.0)])
    assert first["handled"] == 30.0
    assert [round(first[k]) for k in ("drawn", "shown", "letter")] == [35, 60, 42]
    assert round(second["drawn"]) == 200
    assert "shown" not in second and "letter" not in second  # nothing painted after it, and a letter 3 s late is not its own


def test_a_burst_ends_when_the_page_is_quiet(bench):
    paints = [(0.5, 10.0), (1.1, 20.0), (1.4, 20.0), (1.8, 20.0), (3.0, 20.0)]
    first, last, n = bench[0].burst(1.0, paints)
    assert (round(first), round(last), n) == (120, 820, 3)
    assert bench[0].burst(4.0, paints) is None


def test_the_main_page_is_not_the_keyboard(bench):
    pages = [{"title": "SteamVR - Keyboard", "url": "about:blank?1"}, {"title": "SteamVR", "url": "about:blank?2"},
             {"title": "x", "url": "about:blank?key=valve.steam.gamepadui.keyboard"}]
    find = bench[0].find_page
    assert find(pages, "SteamVR") is pages[1]
    assert find(pages, "gamepadui.keyboard", "nothing") is pages[2]
    assert find(pages[:2], "gamepadui.keyboard", "SteamVR - Keyboard") is pages[0]
    with pytest.raises(SystemExit):
        find(pages, "Friends")


def test_frame_rates_of_the_layer(bench):
    assert bench[0].fps("a\nquest1: display: 71.8 fps; per frame\ndisplay: 60.0 fps; per\ndisplay: off\n") == [71.8, 60.0]


def test_every_step_is_undone(bench, capsys):
    done = []

    def gone():
        raise EOFError("closed")

    def failed():
        raise subprocess.TimeoutExpired("sh", 15)

    bench[1].undo(lambda: done.append(1), gone, failed, lambda: done.append(2))
    assert done == [1, 2]
    assert "closed" in capsys.readouterr().err


def test_the_order_turns(bench):
    assert [bench[1].turns(["a", "b"], i) for i in range(3)] == [["a", "b"], ["b", "a"], ["a", "b"]]


def test_steams_processes(bench):
    role = bench[1].role
    assert role("steamwebhelper", {"VizCompositorTh", "x"}) == "steam gpu"
    assert role("steamwebhelper", {"Compositor"}) == "steam renderer"
    assert role("steamwebhelper", {"x"}) == "steam other"


@pytest.mark.skipif(sys.platform == "win32", reason="SIGALRM")
@pytest.mark.parametrize("body, code", [("time.sleep(30)", 1), ("time.sleep(0.1)", 0)])
def test_the_time_limit_ends_it_through_finally(body, code):
    src = ("import sys, time; sys.path.append(%r); import vrsettings; vrsettings.hard_limit(1)\n"
           "try: %s\nfinally: print('undone')\n" % (HERE, body))
    r = subprocess.run([sys.executable, "-c", src], capture_output=True, text=True, timeout=20)
    assert (r.returncode, r.stdout.strip()) == (code, "undone")
