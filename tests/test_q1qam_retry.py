"""Our tab goes into Steam's quick menu as soon as Steam's UI is loaded (src/q1qam/q1qamd, inject_loop)."""
import runpy
from pathlib import Path

import pytest

from conftest import ROOT


class Stop(Exception):
    pass


def run(tmp_path, monkeypatch, chunks_at, found_from, end=400):
    """inject_loop with a made-up clock: chunks_at(t) chunks loaded, the menu found from found_from of them on.
    -> (when the tab came, the times of the tries)"""
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    g = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["inject_loop"].__globals__
    tries, there = [], []

    class Clock:
        now = 1000.0

        def time(self):
            return self.now

        monotonic = time

        def sleep(self, s):
            self.now += s
            if self.now > 1000 + end:
                raise Stop

    clock = Clock()

    class Ws:
        def __init__(self, url):
            self.s, self.events, self.buf = self, [], b""

        def settimeout(self, s):
            pass

        def call(self, *a, **k):
            return {}

        def recv(self):  # nothing comes for the socket's 5 s
            clock.sleep(5)

    def evaluate(ws, expr, wait=15, gesture=True):
        t = clock.now - 1000
        if "idleBackground" in expr:
            return False
        if "getEntriesByType" in expr and "INJECT" not in expr:
            return chunks_at(t)
        if "INJECT" in expr:
            tries.append(t)
            if chunks_at(t) < found_from:
                return "found QAM: no (module, %d chunks)" % chunks_at(t)
            there.append(t)
            return "found QAM: yes (modules), memos 0, swapped 3"
        return 1 if there else 0

    for k, v in dict(time=clock, WS=Ws, evaluate=evaluate, script=lambda: "INJECT", background_idle=lambda: False, log=lambda *a: None,
                     target=lambda: {"webSocketDebuggerUrl": "", "title": "SharedJSContext"}).items():
        monkeypatch.setitem(g, k, v)
    with pytest.raises(Stop):
        g["inject_loop"]()
    return there and there[0], tries


def test_a_try_during_the_loading_is_followed_by_another_once_more_is_loaded(tmp_path, monkeypatch):
    came, tries = run(tmp_path, monkeypatch, lambda t: 45 if t < 12 else 60, 60)
    assert came < 30 and len(tries) == 2


def test_nothing_new_is_tried_once_a_minute_only(tmp_path, monkeypatch):
    came, tries = run(tmp_path, monkeypatch, lambda t: 60, 99)
    assert not came and 5 <= len(tries) <= 8
