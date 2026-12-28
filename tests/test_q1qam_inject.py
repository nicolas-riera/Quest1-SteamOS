"""The quick menu tab's injector (src/q1qam/inject.js) on a made-up Steam UI of ES modules (src/q1qam/test_inject.js,
issue #113). Needs Node.js; skipped without it."""
import io
import json
import os
import runpy
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

import pytest

from conftest import ROOT


def test_inject_finders():
    node = shutil.which("node")
    if not node:
        pytest.skip("no Node.js")
    r = subprocess.run([node, os.path.join(ROOT, "src", "q1qam", "test_inject.js")], capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr


def test_our_token_goes_to_steam_s_own_page_only(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    g = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["target"].__globals__
    page = {"title": "SharedJSContext", "url": "https://steamloopback.host/index.html?IN_GAMEPADUI=true"}
    other = {"title": "SharedJSContext", "url": "https://example.com/?u=https://steamloopback.host/"}
    monkeypatch.setattr("urllib.request.urlopen", lambda *a, **k: io.BytesIO(json.dumps([other] + g["pages"]).encode()))
    g["pages"] = [page]
    assert g["target"]() == page
    g["pages"] = []
    assert g["target"]() is None


def test_nudge_page_gives_the_named_page_one_pixel_and_takes_it_back(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    nudge = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["nudge_page"]
    calls = []

    class Page:
        def __init__(self, url):
            self.url, self.s = url, type("S", (), {"close": lambda s: calls.append("closed " + url)})()

        def call(self, method, params=None, wait=15):
            if method == "Runtime.evaluate":
                return {"result": {"result": {"value": "300x800" if self.url == "menu" else "1280x720"}}}
            calls.append((method, params and params["height"]))

    pages = [{"type": "page", "title": "main", "webSocketDebuggerUrl": "menu"},
             {"type": "page", "title": "other", "webSocketDebuggerUrl": "other"},
             {"type": "page", "title": "main", "webSocketDebuggerUrl": "vr"}]
    g = nudge.__globals__
    monkeypatch.setitem(g, "WS", Page)
    monkeypatch.setattr(g["urllib"].request, "urlopen", lambda *a, **k: io.StringIO(json.dumps(pages)))
    monkeypatch.setattr(g["time"], "sleep", lambda s: None)
    assert nudge({"title": "main", "width": 1280, "height": 720})
    assert calls == ["closed menu", ("Emulation.setDeviceMetricsOverride", 721),
                     ("Emulation.clearDeviceMetricsOverride", None), "closed vr"]
    assert not nudge({"title": "gone", "width": 1280, "height": 720})


def test_idle_background_requires_both_flags_and_no_viewer(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))  # no os.getuid() on Windows
    idle = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))["background_idle"]
    for name in ("UNWORN", "PANELS_OFF", "SPECTATOR", "STREAMING"):
        monkeypatch.setitem(idle.__globals__, name, tmp_path / name)
    assert not idle()
    (tmp_path / "UNWORN").touch()
    assert not idle()
    (tmp_path / "PANELS_OFF").touch()
    assert idle()
    (tmp_path / "SPECTATOR").touch()
    assert not idle()
    (tmp_path / "SPECTATOR").unlink()
    stream = tmp_path / "STREAMING"
    stream.touch()
    assert not idle()
    # vrcompositor refreshes the flag once a second and leaves it after a stream.
    old = time.time() - 5
    os.utime(stream, (old, old))
    assert idle()
    (tmp_path / "UNWORN").unlink()
    assert not idle()


def test_leak_decision_only_idle_and_over_the_limits(tmp_path, monkeypatch):
    monkeypatch.setenv("XDG_RUNTIME_DIR", str(tmp_path))
    g = runpy.run_path(str(Path(ROOT) / "src/q1qam/q1qamd"))
    d = g["leak_decision"]
    idle, every = g["LEAK_IDLE_S"], g["LEAK_EVERY_S"]
    assert not d(300, 1000, idle, every)          # fresh: nothing to do
    assert d(800, 1000, idle, every)              # over the limit, nobody looking
    assert not d(800, 1000, idle - 1, every)      # worn or looked at a moment ago
    assert not d(800, 1000, idle, every - 1)      # ended too recently
    assert d(450, 300, idle, every)               # memory short and the browser big
    assert not d(350, 300, idle, every)           # memory short but the browser small: not its leak
    assert not d(800, 300, idle, every, True)     # stopped beside a PC game: it would end as the menu is opened
    still = g["stands_still"]
    child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
    try:
        if Path("/proc/self/stat").exists():
            assert not still(child.pid)
            os.kill(child.pid, signal.SIGSTOP)
            os.waitpid(child.pid, os.WUNTRACED)
            assert still(child.pid)
    finally:
        child.kill()
        child.wait()
