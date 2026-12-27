"""device/q1anchord.py: how often it asks Meta's engine which map it is in (five programs started each time)."""
from pathlib import Path
from types import SimpleNamespace
import runpy

import pytest


@pytest.fixture
def anchord(root):
    return runpy.run_path(str(Path(root) / "device/q1anchord.py"))


def test_steady_only_in_the_saved_map(anchord):
    steady, calm = anchord["steady"], SimpleNamespace(lost=False, reloc=False)
    assert steady("a", "a", "a", "tracking", calm)
    assert not steady("", "", "", "tracking", calm)        # no saved map: each look counts to persist one
    assert not steady("a", "b", "a", "relocalizing", calm)  # another map
    assert not steady("a", "a", "", "tracking", calm)      # the saved map, for one look so far
    # the engine's log is read at each look: what it says asks again at once
    assert not steady("a", "a", "a", "tracking", SimpleNamespace(lost=True, reloc=False))
    assert not steady("a", "a", "a", "tracking", SimpleNamespace(lost=False, reloc=True))
    assert 1 < anchord["ASK_EVERY"] <= 10


def test_engine_pid_starts_no_program_while_it_runs(anchord, monkeypatch):
    engine_pid, scope = anchord["engine_pid"], anchord["engine_pid"].__globals__
    names = {"/proc/42/comm": "trackingservice"}
    monkeypatch.setitem(scope, "read", lambda p: names.get(p, ""))
    ran = []
    monkeypatch.setattr(scope["subprocess"], "run", lambda *a, **k: ran.append(a) or SimpleNamespace(returncode=0, stdout="43\n"))
    assert engine_pid("42") == "42" and not ran
    names.clear()  # it went, or its number is another program's
    assert engine_pid("42") == "43" and len(ran) == 1


def test_only_a_playspace_someone_drew_saves_the_map_at_once(anchord):
    """SteamVR writes its default at an installation's first start: the map of a headset on a table was saved then, and the room
    built on it (2026-12-23)."""
    drawn = anchord["saved_by_the_user"]
    assert drawn(1.0, 2.0, True)
    assert not drawn(None, 2.0, True)   # its first writing
    assert not drawn(1.0, 2.0, False)   # nobody in the headset
    assert not drawn(2.0, 2.0, True) and not drawn(2.0, None, True)


class Stop(BaseException):
    """Ends main()'s loop, which goes on after any Exception."""


@pytest.fixture
def running(anchord, monkeypatch, tmp_path):
    """main() in a made-up engine and time: each look takes 3 s, and the network sets the wall clock 10 h ahead after `jump_at`."""
    scope = anchord["main"].__globals__
    run = SimpleNamespace(up=20.0, jump_at=9.0, until=0.0, saved="", current="b" * 36, states=[], persisted=[])
    start = run.up

    def sleep(s):
        run.up += s
        if run.up - start >= run.until:
            raise Stop

    clock = SimpleNamespace(time=lambda: 1.8e9 + run.up + (36000 if run.up - start >= run.jump_at else 0), monotonic=lambda: run.up,
                            sleep=sleep, strftime=lambda *a: "", localtime=lambda *a: SimpleNamespace(tm_gmtoff=0))
    monkeypatch.setitem(scope, "time", clock)
    for name in ("MAPLOG", "CLEAR", "PANELS_OFF", "UNWORN", "MAPSTATE"):
        monkeypatch.setitem(scope, name, str(tmp_path / name))
    monkeypatch.setitem(scope, "write_atomic", lambda p, v: run.states.append((run.up - start, v)) if p == scope["STATE"] else
                        Path(p).write_text(v) if p == scope["MAPSTATE"] else None)
    monkeypatch.setitem(scope, "read", lambda p: run.saved if p == scope["MAPUUID"] else "")
    monkeypatch.setitem(scope, "engine_pid", lambda known="": "42")
    monkeypatch.setitem(scope, "chap_mtime", lambda: None)
    monkeypatch.setitem(scope, "svc", lambda *a: [])
    monkeypatch.setitem(scope, "string16", lambda words: run.current)
    monkeypatch.setitem(scope, "mapdb_sig", lambda d=None: (("map", 1, 1),))
    monkeypatch.setitem(scope, "mapdb_stats", lambda: (1, 1))
    monkeypatch.setitem(scope, "backup", lambda: True)
    monkeypatch.setitem(scope, "place_room_anchor", lambda handles: None)
    monkeypatch.setitem(scope, "persist", lambda: run.persisted.append(run.up - start))
    monkeypatch.setitem(scope, "print", lambda *a, **k: None)

    def go(seconds):
        run.until = seconds
        with pytest.raises(Stop):
            anchord["main"]()
        return run
    run.go = go
    return run


def test_the_clock_set_by_the_network_is_no_time_worn_without_the_map(running):
    """The saved map is looked for as the network comes: ten hours were not worn without it."""
    running.saved = "a" * 36
    running.go(200)
    assert running.states[0][1] == "unknown"
    assert running.states[1][1] == "anchor" and 118 < running.states[1][0] < 130 and len(running.states) == 2


def test_the_clock_set_by_the_network_saves_no_map_of_a_few_seconds(running):
    running.go(60)
    assert running.persisted and running.persisted[0] > 44


TRY = "I/[CT]: VegaTrackTracker: Starting map tracking on map. SubmapId Submap id = 2, version = 1 Active contexts: 2"
FAILED = "W/[CT]: VEGA:MAP_TRACKING_HM: Validation failed after 0.04 seconds of bad frames. Switching from Validating to NoTracking"
VALID = "I/[CT]: VEGA:MAP_TRACKING_HM: Map valid. succeeded after 0.08 seconds of good frames. Switching from Validating to Tracking."
LOST = "W/[CT]: VEGA:MAP_TRACKING_HM: Map tracking lost after 5 seconds of bad frames. Switching from Tracking to NoTracking."


@pytest.mark.parametrize("lines, lost", [
    ([VALID, TRY, FAILED, TRY, FAILED], False),  # another submap tried beside the one tracked: worn for minutes, the walls hidden
    ([VALID, LOST], True),
    ([VALID, LOST, TRY, FAILED], True),          # tried again, not found
    ([VALID, LOST, TRY], True),                  # a try that starts has found nothing yet
    ([VALID, LOST, TRY, FAILED, TRY, VALID, TRY, FAILED], False),
])
def test_a_submap_tried_in_vain_is_no_lost_map(anchord, monkeypatch, tmp_path, lines, lost):
    monkeypatch.setitem(anchord["main"].__globals__, "MAPLOG", str(tmp_path / "none"))
    engine = anchord["Engine"]()
    for line in lines:
        engine.event(line, 1.0)
    assert engine.lost is lost


@pytest.mark.parametrize("saved, current, state", [
    ("b" * 36, "b" * 36, "bad"),   # in the saved map: the anchors decide (chaperone_show.h), for as long as it lasts
    ("a" * 36, "b" * 36, "lost"),  # in another one: its frame is not the room's
    ("", "b" * 36, "lost"),        # none saved: no anchors to ask
])
def test_a_loss_in_the_saved_map_is_left_to_the_anchors(anchord, running, monkeypatch, tmp_path, saved, current, state):
    monkeypatch.setattr(anchord["Engine"], "feed", lambda self, now: self.event(LOST, now))
    running.saved, running.current = saved, current
    running.go(30)
    assert (tmp_path / "MAPSTATE").read_text() == state
