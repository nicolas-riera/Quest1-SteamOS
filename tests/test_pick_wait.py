"""One controller a hand (src/q1track/q1jedi.c): a press on the other one reaches the sensors HAL, through both preloaded libraries."""
import os
import shutil
import subprocess
import sys

import pytest

SRC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src", "q1track")


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="LD_PRELOAD and gettid() as on the headset")
@pytest.mark.parametrize("preload,side", [(["q1wmrhal", "q1jedi"], "left"), (["q1wmrhal", "q1jedi"], "right"), (["q1jedi"], "left")],
                         ids=["both, left", "both, right", "q1jedi alone"])
def test_a_press_reaches_the_hal(tmp_path, preload, side):
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc:
        pytest.skip("no C compiler")
    source = os.path.join(SRC, "test_pick_wait.c")

    def build(out, src, *more):
        b = subprocess.run([cc, "-O2", "-std=gnu11", "-o", str(tmp_path / out), src, *more], capture_output=True, text=True)
        assert b.returncode == 0, b.stderr

    build("libsyncboss.so", source, "-DFAKE_LIB", "-shared", "-fPIC")
    for name in preload:
        build("lib%s.so" % name, os.path.join(SRC, name + ".c"), "-shared", "-fPIC", "-ldl", "-lpthread", "-lm",
              '-DQ1VTHAL_SHM_PATH="%s"' % (tmp_path / "vtouch-hal"))  # q1wmrhal makes that file: not in the PC's /dev/shm
    build("hal", source, "-rdynamic", "-L", str(tmp_path), "-lsyncboss", "-lpthread")
    env = dict(os.environ, LD_LIBRARY_PATH=str(tmp_path), LD_PRELOAD=":".join(str(tmp_path / ("lib%s.so" % n)) for n in preload))
    r = subprocess.run([str(tmp_path / "hal")] + (["right"] if side == "right" else []), env=env, capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stdout + r.stderr[-2000:]
