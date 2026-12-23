"""device/q1-trim.sh: the storage is told its free blocks every 3 days, only while nobody wears the headset, a GB at a time."""
import os
import subprocess

import pytest
from conftest import ROOT

pytestmark = pytest.mark.skipif(os.name == "nt", reason="no POSIX sh on this PC")


@pytest.fixture
def run(tmp_path):
    b = tmp_path / "bin"
    b.mkdir()
    for name, text in (("fstrim", 'echo "$2" >> "$LOG"; [ "$2" != "$OFF_AT" ] || rm -f "$UNWORN"'), ("mountpoint", "exit 1"),
                       ("stat", 'echo "$((4096 * 256 * 5 + 100)) * 1024"')):  # 5 GB and a bit
        (b / name).write_text("#!/bin/sh\n" + text + "\n")
        (b / name).chmod(0o755)
    env = dict(os.environ, PATH="%s:%s" % (b, os.environ["PATH"]), LOG=str(tmp_path / "log"), STATE=str(tmp_path / "state"),
               UNWORN=str(tmp_path / "unworn"), PAUSE="0", OFF_AT="none")

    def go(unworn=True, **kw):
        if unworn:
            (tmp_path / "unworn").touch()
        subprocess.run(["sh", os.path.join(ROOT, "device", "q1-trim.sh")], env=dict(env, **kw), check=True, capture_output=True)
        log = tmp_path / "log"
        done = log.read_text().split() if log.exists() else []
        log.unlink(missing_ok=True)
        return done
    go.dir = tmp_path
    return go


def test_all_of_it_then_not_for_three_days(run):
    assert run() == ["%dGiB" % n for n in range(6)]
    assert run() == []
    os.utime(run.dir / "state", (1e9, 1e9))
    assert len(run()) == 6


def test_never_while_it_is_worn(run):
    assert run(unworn=False) == []
    assert run(OFF_AT="2GiB") == ["0GiB", "1GiB", "2GiB"]  # put on in the middle
    assert run(unworn=False) == []
    assert run() == ["3GiB", "4GiB", "5GiB"] and run() == []
