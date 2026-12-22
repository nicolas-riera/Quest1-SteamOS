"""tools/headset-dev/roomview-watch.sh: its syntax, its arguments, and a short run off the headset."""
import os
import shutil
import subprocess

import pytest

# A POSIX shell script for the headset (busybox/dash/bash all run it): it needs sh, timeout, tail, grep, cut and date,
# which a Linux PC has. macOS lacks timeout(1) unless coreutils is installed, and Windows has none of them.
NEEDS = ("sh", "timeout", "tail", "grep", "cut", "date")
pytestmark = pytest.mark.skipif(
    os.name != "posix" or any(shutil.which(t) is None for t in NEEDS),
    reason="needs a POSIX system with sh, timeout, tail, grep, cut and date",
)

SCRIPT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "headset-dev",
                      "roomview-watch.sh")


def sh(*args, timeout=60, cwd=None):
    return subprocess.run(["sh", SCRIPT, *args], capture_output=True, text=True, timeout=timeout, cwd=cwd)


def test_syntax():
    assert subprocess.run(["sh", "-n", SCRIPT]).returncode == 0


@pytest.mark.parametrize("args", [(), ("5",)])
def test_missing_arguments_stop_it(args, tmp_path):
    r = sh(*args, cwd=tmp_path)
    assert r.returncode != 0
    assert not list(tmp_path.iterdir())


def test_short_run_ends_on_time_with_its_summary(tmp_path):
    """Off the headset none of its sources exist: it must still stop after SECONDS and write its summary, which the
    reproduction's count (' vrlink .*telling host') must not match."""
    out = tmp_path / "rv.log"
    r = sh("2", str(out), timeout=60)
    assert r.returncode == 0, r.stderr
    lines = out.read_text().splitlines()
    assert lines[-1].endswith("done: 0 'telling host' lines")
    assert not [l for l in lines if " vrlink " in l and "telling host" in l]
