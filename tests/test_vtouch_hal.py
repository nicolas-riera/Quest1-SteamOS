"""The made-up Touch controller a WMR one is for Meta's tracking (src/q1track/q1wmrhal.c, src/q1wmr/q1vtouch_model.h): what Meta's sensors
HAL gets through both preloaded libraries, without any Touch controller, with a Quest 1 and a Quest 2 one of the same hand, after a
restart. src/q1track/test_vtouch_hal.c has the scenarios; they run side by side, in real time."""
import os
import shutil
import subprocess
import sys

import pytest

SRC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "q1track")
# two<Quest 1 first><Quest 1 on><Quest 2 on>
SCENARIOS = ["none", "restart", "busy", "calls"] + ["two%d%d%d" % (a, b, c) for a in (0, 1) for b in (0, 1) for c in (0, 1)]


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="LD_PRELOAD and gettid() as on the headset")
def test_what_metas_hal_gets(tmp_path):
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        pytest.skip("no C compiler")
    source = os.path.join(SRC, "test_vtouch_hal.c")

    def build(out, src, *more):
        b = subprocess.run([cc, "-O2", "-std=gnu11", "-w", "-o", str(out), src, *more, "-lm"], capture_output=True, text=True)
        assert b.returncode == 0, b.stderr

    build(tmp_path / "libsyncboss.so", source, "-DFAKE_LIB", "-shared", "-fPIC")
    build(tmp_path / "libq1jedi.so", os.path.join(SRC, "q1jedi.c"), "-shared", "-fPIC", "-ldl", "-lpthread")
    build(tmp_path / "hal", source, "-rdynamic", "-L", str(tmp_path), "-lsyncboss", "-lpthread")
    runs = []
    for s in SCENARIOS:
        d = tmp_path / s
        d.mkdir()
        build(d / "libq1wmrhal.so", os.path.join(SRC, "q1wmrhal.c"), "-shared", "-fPIC", "-ldl",
              *['-D%s="%s/%s"' % (k, d, v) for k, v in (("Q1WMR_SHM_PATH", "wmr"), ("Q1VTOUCH_SHM_PATH", "vtouch"),
                                                       ("Q1VTHAL_SHM_PATH", "hal"), ("CAL_CACHE", "cal/%016llx"))])
        env = dict(os.environ, LD_LIBRARY_PATH=str(tmp_path), LD_PRELOAD="%s:%s" % (d / "libq1wmrhal.so", tmp_path / "libq1jedi.so"))
        runs.append((s, subprocess.Popen([str(tmp_path / "hal"), str(d), s], env=env, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True)))
    bad = []
    for s, p in runs:
        out, _ = p.communicate(timeout=90)
        if p.returncode or not out.rstrip().endswith("ok"):
            bad.append("%s (%d):\n%s" % (s, p.returncode, out[-3000:]))
    assert not bad, "\n".join(bad)
