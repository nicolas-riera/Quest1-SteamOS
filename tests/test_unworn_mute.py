"""The microphone muted while the headset is taken off comes back when it is put on (src/q1qam/q1qamd, mute_loop), also when
WirePlumber gives a device its old mute back just after a start (2026-12-22: the microphone stayed silent in every app until
the user moved its volume)."""
import json
import runpy
from pathlib import Path

import pytest

from conftest import ROOT

MICS = ["quest1-mic", "quest1-mic-aec", "quest1-mic-clean"]


class Stop(Exception):
    pass


def run(tmp_path, monkeypatch, script, muted=(), saved=None, sound=False, end=100):
    """mute_loop with a made-up clock and PipeWire; script: {second: what happens then (a function of the muted set)}."""
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    g = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["mute_loop"].__globals__
    state, todo, seen = set(muted), dict(script), {}
    unworn, saved_file = tmp_path / "unworn", tmp_path / "state" / "unworn-muted.json"
    if saved is not None:
        saved_file.parent.mkdir()
        saved_file.write_text(json.dumps({"source": saved}))

    class Clock:
        now = 0.0

        def monotonic(self):
            return self.now

        def sleep(self, s):
            self.now += s
            seen[self.now] = set(state)
            for t in sorted(t for t in todo if t <= self.now):
                do = todo.pop(t)
                unworn.touch() if do == "off" else unworn.unlink() if do == "on" else do(state)
            if self.now >= end:
                raise Stop

    def pactl(*a):
        if a[:2] == ("list", "short"):
            return "".join("%d\t%s\tPipeWire\n" % (i, n) for i, n in enumerate(MICS if a[2] == "sources" else ["quest1-output"]))
        if a[0].startswith("get-"):
            return "Mute: %s\n" % ("yes" if a[1] in state else "no")
        (state.add if a[2] == "1" else state.discard)(a[1])
        return ""
    for k, v in dict(time=Clock(), pactl=pactl, UNWORN=str(unworn), MUTED_FILE=str(saved_file), log=lambda *a: None,
                     mute_conf=lambda: {"mic": True, "sound": sound}).items():
        monkeypatch.setitem(g, k, v)
    with pytest.raises(Stop):
        g["mute_loop"]()
    return state, seen


def test_taken_off_and_put_on(tmp_path, monkeypatch):
    state, seen = run(tmp_path, monkeypatch, {70: "off", 80: "on"})
    assert seen[75] == set(MICS) and state == set()


def test_the_users_own_mute_stays(tmp_path, monkeypatch):
    state, _ = run(tmp_path, monkeypatch, {70: "off", 80: "on"}, muted=["quest1-mic-clean"])
    assert state == {"quest1-mic-clean"}


def test_a_mute_given_back_late_at_the_start(tmp_path, monkeypatch):
    late = {1: lambda s: s.add("quest1-mic-clean")}  # after the first look
    state, seen = run(tmp_path, monkeypatch, late, saved=MICS)
    assert seen[10] == set() and state == set()


def test_taken_off_again_before_it_is_noticed(tmp_path, monkeypatch):
    # as at 20:54:12 and :13 that day: the mute is not the user's
    state, seen = run(tmp_path, monkeypatch, {1: lambda s: (s.add("quest1-mic-clean")), 1.2: "off", 70: "on"}, saved=MICS)
    assert seen[60] == set(MICS) and state == set()


def test_a_mute_by_hand_later_stays(tmp_path, monkeypatch):
    state, _ = run(tmp_path, monkeypatch, {1: lambda s: s.add("quest1-mic-clean"), 30: lambda s: s.add("quest1-mic-clean"),
                                           70: lambda s: s.add("quest1-mic")}, saved=MICS)
    assert state == {"quest1-mic-clean", "quest1-mic"}
