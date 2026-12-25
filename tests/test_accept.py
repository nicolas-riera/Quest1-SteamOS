"""tools/headset-dev/accept.py: what of Monado's reports counts for a scene, and when a scene holds. The scenes themselves need the headset."""
import importlib.util
from pathlib import Path

import pytest

WARP = "direct: %.1f/s warped (%.1f/s new), gpu %.2f ms avg (max %.2f), late %d"
PICS = "pictures by themselves: %.1f/s shown, 0.2/s replaced before they were, 1.80 ms"


@pytest.fixture
def accept(root):
    spec = importlib.util.spec_from_file_location("accept", Path(root) / "tools" / "headset-dev" / "accept.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_the_report_that_began_before_the_scene_is_left_out(accept):
    r = accept.read_rates("\n".join([WARP % (103.9, 20.0, 9.0, 12.0, 50), WARP % (103.9, 103.0, 2.5, 4.0, 1), WARP % (103.9, 101.0, 3.5, 5.0, 2)]))
    assert r["new"] == [103.0, 101.0] and r["late"] == 3 and r["warp"] == 3.0 and r["warp_max"] == 5.0 and r["own"] is None


def test_a_streams_own_pictures_count_and_not_vrcompositors_frames(accept):
    lines = []
    for own, shown in ((60, 90), (52, 103.7), (34, 103.5)):
        lines += [WARP % (103.9, own, 2.5, 4.0, 0), PICS % shown]
    r = accept.read_rates("\n".join(lines + ["spectator: 34.6 frames/s, gpu 1.10 ms"]))
    assert r["new"] == [103.7, 103.5] and r["own"] == 43 and r["spectator"] == [(34.6, 1.1)]
    assert accept.holds(r["new"], 103.9)


@pytest.mark.parametrize("new, ok", [([103.0, 102.5], True), ([101.0, 101.5], False), ([103.9] * 5 + [95.0], False), ([], False)])
def test_a_scene_holds(accept, new, ok):
    assert accept.holds(new, 103.9) is ok


def test_a_page_that_stands_still_was_not_scrolled(accept):
    """Until 2026-12-25 the bench scrolled down only: a page 105 px longer than its window was at 3 places and stood still for the rest of the scene."""
    assert not accept.moved(3, 9) and not accept.moved(0, 9) and accept.moved(18, 9)


def test_the_spectator_leaves_nothing_behind(accept, tmp_path, monkeypatch):
    left = tmp_path / "quest1-spectator"
    left.write_text("1280x720 34\n")

    class Encoder:
        def __init__(self, *a, **k): pass
        def poll(self): return None
        def terminate(self): pass
        def wait(self, t): pass
    monkeypatch.setattr(accept, "SPECTATED", str(left))
    monkeypatch.setattr(accept.subprocess, "Popen", Encoder)
    monkeypatch.setattr(accept.time, "sleep", lambda s: None)
    monkeypatch.setattr("builtins.open", lambda *a, **k: (tmp_path / "log").open("w"))
    b = accept.Bench(1, [], 104)
    b.scenes = lambda tag="": None
    b.with_spectator()
    assert not left.exists() and b.results == [True]


def test_the_desktops_own_shell_is_found_and_its_whole_environment(accept, tmp_path, monkeypatch):
    """What runs in the desktop needs the environment of that desktop, not that of another shell of Plasma's."""
    envs = {"/proc/11/environ": b"XDG_RUNTIME_DIR=/run/user/1000\0DISPLAY=:0\0", "/proc/12/environ": b"A=b=c\0XDG_RUNTIME_DIR=/run/user/1000/nested_plasma\0WAYLAND_DISPLAY=w\0"}
    real = open

    def fake(path, *a, **k):
        if str(path).startswith("/proc/1"):
            f = tmp_path / "environ"
            f.write_bytes(envs[path])
            return real(f, *a, **k)
        return real(path, *a, **k)
    monkeypatch.setattr("builtins.open", fake)
    monkeypatch.setattr(accept, "sh", lambda *a, **k: "11\n12\n")
    assert accept.Desktop.shell() == {"A": "b=c", "XDG_RUNTIME_DIR": "/run/user/1000/nested_plasma", "WAYLAND_DISPLAY": "w"}
    monkeypatch.setattr(accept, "sh", lambda *a, **k: "11\n")
    assert accept.Desktop.shell() is None
