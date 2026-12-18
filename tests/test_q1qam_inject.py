"""The quick menu tab's injector (src/q1qam/inject.js) on a made-up Steam UI of ES modules (src/q1qam/test_inject.js,
issue #113). Needs Node.js; skipped without it."""
import os
import shutil
import subprocess

import pytest

from conftest import ROOT


def test_inject_finders():
    node = shutil.which("node")
    if not node:
        pytest.skip("no Node.js")
    r = subprocess.run([node, os.path.join(ROOT, "src", "q1qam", "test_inject.js")], capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr
