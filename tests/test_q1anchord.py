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
