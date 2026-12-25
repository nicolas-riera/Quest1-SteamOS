"""tools/headset-dev/startmon.py: the rates, gaps and shares it works out of what every vsync showed."""
import importlib.util
from pathlib import Path

import pytest


@pytest.fixture
def mon(root):
    spec = importlib.util.spec_from_file_location("startmon", Path(root) / "tools/headset-dev/startmon.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_the_worst_second_and_the_longest_gap(mon):
    # 104 a second, half of them for two seconds, and a hole of 0.6 s in the middle of it
    t = [i / 104 for i in range(1040) if not 4 <= i / 104 < 6 or (i % 2 == 0 and not 4.8 <= i / 104 < 5.4)]
    ticks = [(i / 104, 104) for i in range(1040)]
    gap, at = mon.gaps(t, 0, 10)
    assert 0.6 <= gap < 0.63 and 4.7 < at < 4.81
    assert 20 <= mon.worst(t, 0, 10, 1) <= 24
    assert 70 < mon.worst(t, 0, 10, 5) < 80
    assert mon.worst(t, 6, 10, 5) == pytest.approx(104, abs=1)  # shorter than 5 s: the whole of it
    assert mon.under(ticks, t, 0, 10) == pytest.approx(2, abs=0.21)
    assert mon.under(ticks, t, 6, 10) == 0


def test_the_gpu_by_who_queued_it(mon):
    text = ("  q1compat submi-812   [004] d..2   100.100000: adreno_cmdbatch_queued: ctx=7 ctx_prio=1 ts=5 flags=X\n"
            "          <idle>-0     [000] d.h2   100.110000: adreno_cmdbatch_retired: ctx=7 ctx_prio=1 ts=5 inflight=0 recovery=0 flags=X start=19200000 retire=19296000 x\n"
            "          <idle>-0     [000] d.h2   100.120000: adreno_cmdbatch_retired: ctx=9 ctx_prio=1 ts=5 inflight=0 recovery=0 flags=X start=0 retire=19200 x\n")
    assert mon.Gpu.batches(text) == [(100.11, 5.0, "q1compat submi"), (100.12, 1.0, "ctx9")]
