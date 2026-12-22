"""q1-core, the kernel's core dump handler (device/holo-perf.sh): Steam restarted when its shared memory is broken."""
import os
import re
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT

pytestmark = pytest.mark.skipif(sys.platform == "win32" or not shutil.which("sh"), reason="needs a POSIX sh")


@pytest.fixture
def crash(tmp_path):
    text = open(os.path.join(ROOT, "device/holo-perf.sh"), encoding="utf-8").read()
    func = re.search(r"^steam_bus\(\) \{.*?^\}\n", text, re.S | re.M).group(0)
    (tmp_path / "bin").mkdir()
    for name, body in (("systemctl", 'echo "$@" >> "%s/calls"' % tmp_path), ("date", 'cat "%s/now"' % tmp_path)):
        p = tmp_path / "bin" / name
        p.write_text("#!/bin/sh\n%s\n" % body)
        p.chmod(0o755)

    def run(now, signal=7, exe="/home/steamos/.local/share/Steam/steamrtarm64/steamwebhelper"):
        (tmp_path / "now").write_text("%d\n" % now)
        d = tmp_path / "proc" / "42"
        d.mkdir(parents=True, exist_ok=True)
        if os.path.lexists(d / "exe"):
            os.remove(d / "exe")
        os.symlink(exe, d / "exe")
        env = dict(os.environ, PATH="%s/bin:%s" % (tmp_path, os.environ["PATH"]), PROC=str(tmp_path / "proc"),
                   KMSG=str(tmp_path / "kmsg"))
        subprocess.run(["sh", "-c", func + 'steam_bus 42 %d "%s"' % (signal, tmp_path)], env=env, check=True)
        calls = tmp_path / "calls"
        return calls.read_text().splitlines() if calls.exists() else []
    return run


def test_three_in_a_minute_restart_steam_once(crash):
    assert crash(1000) == [] and crash(1001, exe="/opt/steamvr/bin/linuxarm64/vrserver") == []
    assert crash(1010) == ["--no-block restart steam.service"]
    for t in (1020, 1030, 1040, 1050):  # still dying while Steam restarts: not again within 3 minutes
        assert len(crash(t)) == 1
    assert len(crash(1200)) == 1 and len(crash(1210)) == 1 and len(crash(1220)) == 2


def test_other_crashes_do_not_count(crash):
    for t in range(1000, 1050, 10):
        assert crash(t, signal=11) == []
        assert crash(t, exe="/usr/bin/plasmashell") == []
    for t in (2000, 2070, 2140, 2210):  # far apart
        assert crash(t) == []
