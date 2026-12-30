"""The verdict on a version on trial (installer/update.py confirm): kept or not, whatever the wall clock does."""
import contextlib
import os
import sys
import types

import pytest

from conftest import ROOT

pytestmark = pytest.mark.skipif(sys.platform == "win32", reason="update.py needs fcntl")
sys.path.insert(0, os.path.join(ROOT, "installer"))


class Trial:
    """A Sysroot that runs version "new" on trial."""

    def __init__(self):
        self.d = {"try": ["new", "2", "a"]}

    def running(self):
        return "new"

    def get(self, k):
        return self.d.get(k)

    def set(self, k, *v):
        self.d[k] = list(v)

    def unset(self, k):
        self.d.pop(k, None)


def verdict(monkeypatch, health, wall):
    """confirm() with a made-up clock: 5 s pass at each look, wall(t) is the wall clock after t seconds."""
    import update
    sr, t, said = Trial(), [0.0], []
    clock = types.SimpleNamespace(monotonic=lambda: t[0], time=lambda: wall(t[0]),
                                  sleep=lambda s: t.__setitem__(0, t[0] + s))
    monkeypatch.setattr(update, "time", clock)
    monkeypatch.setattr(update, "mounted", lambda a: contextlib.nullcontext(sr))
    monkeypatch.setattr(update, "healthy", lambda: health(t[0]))
    monkeypatch.setattr(update, "keep", lambda sr, me: said.append("kept"))
    monkeypatch.setattr(update, "run", lambda *c: said.append(" ".join(c)))
    update.confirm(types.SimpleNamespace(timeout=420, steady=60))
    return said, t[0], sr


UP = {"steam.service": ("active", 0)}


def test_kept_when_the_network_sets_the_clock(monkeypatch):
    # the headset starts with the clock of its last shutdown; the network corrects it by a month 20 s later
    said, t, _ = verdict(monkeypatch, lambda t: UP, lambda t: t + (2.6e6 if t > 20 else 0))
    assert said == ["kept"] and 60 <= t <= 70


def test_steady_is_measured_not_jumped_over(monkeypatch):
    said, t, _ = verdict(monkeypatch, lambda t: {"steam.service": ("active", int(t) // 40)}, lambda t: t * 1000)
    assert said == ["systemctl reboot"] and t >= 420


def test_not_kept_when_it_does_not_run(monkeypatch):
    said, t, sr = verdict(monkeypatch, lambda t: {"steam.service": ("failed", 5)}, lambda t: t)
    assert said == ["systemctl reboot"] and sr.get("failed")[0] == "new" and not sr.get("try")


def test_kept_while_something_else_holds_the_lock(tmp_path):
    """quest1-update complete puts its files in place (quest1-complete.timer, 2 min after the start) as the version on trial is to be kept: confirm
    waits for it. Refused, it would end there, and the version would go back after its three starts."""
    import threading
    import time

    import sysroot
    import update
    sr = sysroot.Sysroot(str(tmp_path))
    for v in ("1-old", "2-new"):
        os.makedirs(sr.p("quest1/roots", v, "usr/lib/systemd"))
        for f in ("usr/lib/systemd/systemd", ".complete"):
            open(sr.p("quest1/roots", v, f), "w").close()
    sr.set("default", "1-old")
    sr.set("try", "2-new", 2, "-")
    held = threading.Event()

    def complete():
        with update.lock(sr):
            held.set()
            time.sleep(1)
    other = threading.Thread(target=complete)
    other.start()
    held.wait()
    with pytest.raises(update.Error, match="already in progress"):
        with update.lock(sr):  # an update that somebody asks for is refused, as before
            pass
    update.keep(sr, "2-new")
    other.join()
    assert (sr.get("default"), sr.get("previous"), sr.get("try")) == (["2-new"], ["1-old"], [])
