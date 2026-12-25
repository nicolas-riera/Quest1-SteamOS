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


@pytest.mark.skipif(not shutil.which("zstd") or not shutil.which("flock"), reason="needs zstd and flock")
@pytest.mark.parametrize("conf,written", [(None, 1), ("log=on\n", 1), ("log=off\n", 0), (" log = off\r\n", 0),
                                          ("log=offline\n", 1), ("log=off\nlog=on\n", 1)])
def test_no_core_with_the_logs_off(tmp_path, conf, written):
    text = open(os.path.join(ROOT, "device/holo-perf.sh"), encoding="utf-8").read()
    script = re.search(r"^cat > /usr/local/sbin/q1-core <<'EOF'\n(.*?)^EOF$", text, re.S | re.M).group(1)
    (tmp_path / "q1-core").write_text(script)
    if conf is not None:
        (tmp_path / "log.conf").write_bytes(conf.encode())
    env = dict(os.environ, CORES=str(tmp_path / "cores"), CONF=str(tmp_path / "log.conf"), KMSG=str(tmp_path / "kmsg"),
               RUNDIR=str(tmp_path), PROC=str(tmp_path / "proc"))
    subprocess.run(["sh", str(tmp_path / "q1-core"), "42", "11", "1000", "vrserver"], input=b"memory", env=env, check=True)
    cores = list((tmp_path / "cores").glob("core.*"))
    if not written:
        assert cores == [] and not (tmp_path / "kmsg").exists()  # no line in the kernel's log either
        return
    # a full disk under the test drops it too: only then may a wanted core be missing
    if "low disk" not in (tmp_path / "kmsg").read_text():
        assert len(cores) == written


@pytest.mark.skipif(not shutil.which("zstd") or not shutil.which("flock"), reason="needs zstd and flock")
def test_cores_bounded_in_bytes(tmp_path):
    text = open(os.path.join(ROOT, "device/holo-perf.sh"), encoding="utf-8").read()
    script = re.search(r"^cat > /usr/local/sbin/q1-core <<'EOF'\n(.*?)^EOF$", text, re.S | re.M).group(1)
    (tmp_path / "q1-core").write_text(script)
    cores = tmp_path / "cores"
    cores.mkdir()
    old = cores / "core.old.1.1.zst"
    old.write_bytes(b"x" * 1000)
    os.utime(old, (1, 1))
    env = dict(os.environ, CORES=str(cores), CONF=str(tmp_path / "none"), KMSG=str(tmp_path / "kmsg"),
               RUNDIR=str(tmp_path), PROC=str(tmp_path / "proc"), CORES_MAX="500")
    subprocess.run(["sh", str(tmp_path / "q1-core"), "42", "11", "1000", "vrserver"], input=b"memory", env=env, check=True)
    if "low disk" not in (tmp_path / "kmsg").read_text():
        assert [p.name for p in cores.glob("core.*")] == ["core.vrserver.42.1000.zst"]
        # one that is over it alone goes, and does not take the others with it
        subprocess.run(["sh", str(tmp_path / "q1-core"), "43", "11", "1001", "steam"], input=os.urandom(5000), env=env, check=True)
        assert [p.name for p in cores.glob("core.*")] == ["core.vrserver.42.1000.zst"]
