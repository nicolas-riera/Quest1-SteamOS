"""The quick menu tab's injector (src/q1qam/inject.js) on a made-up Steam UI of ES modules (src/q1qam/test_inject.js,
issue #113). Needs Node.js; skipped without it."""
import os
import runpy
import shutil
import subprocess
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
