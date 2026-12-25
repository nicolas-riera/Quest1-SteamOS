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


def test_who_ran_and_who_waited(mon):
    text = ("n 7 7 vrcompositor|RenderThread\nn 8 7 vrcompositor|submit\nn 9 9 vrwebhelper|main\nt 1000000000\ns 7 100 200\ns 8 5 5\ns 9 1000 0\nv 1 2 3 400 1900 2300 710\n"
            "t 1100000000\ns 7 50000100 20000200\nv 2 2 3 390 1900 2300 710\n"
            "n 11 11 vrlink|vrlink\nt 1200000000\ns 7 100000100 40000200\ns 9 201000 0\ns 11 60000000 1000000\nv 3 2 3 380 1900 2300 710\n")
    s = mon.Sched(text)
    u = s.use(1.0, 1.2)
    assert u["vrcompositor"] == [pytest.approx(50), pytest.approx(20)]
    assert u["vrlink"][0] == pytest.approx(30)  # it began in that time: all of its own
    assert s.use(1.0, 1.1, lambda p, t: t if p == "vrcompositor" else None) == {"RenderThread": [pytest.approx(50), pytest.approx(20)], "submit": [0, 0]}
    assert mon.busiest(u) == "vrcompositor 50, vrlink 30"
    assert [v[3] for _, v in s.v] == [400, 390, 380]


def test_the_vsyncs_after_a_power_up(root, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(root) / "tools/headset-dev"))
    import powerups
    t = [(10.0, 0, 1, 5, 90), (10.0111, 0, 2, 5, 90), (10.64, 0, 3, 5, 90), (10.6496, 0, 4, 5, 90), (10.6593, 0, 5, 5, 104)]
    assert powerups.periods(t, 10.64) == "90:9.60 104:9.70"


def test_a_page_s_functions_by_their_own_time(root, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(root) / "tools/headset-dev"))
    import startpages
    f = lambda i, n: {"id": i, "callFrame": {"functionName": n, "url": "http://127.0.0.1:27062/dashboard/a.js?x=1", "lineNumber": 9}}
    p = {"nodes": [f(1, "render"), f(2, "")], "samples": [1, 2, 1], "timeDeltas": [1000, 500, 2000]}
    assert startpages.self_times(p) == [(3.0, "render a.js:10"), (0.5, "(anon) a.js:10")]
    ev = [{"ph": "X", "pid": 5, "name": "CefX::OnPaint", "dur": 4000}, {"ph": "X", "pid": 5, "name": "CefX::OnPaint", "dur": 2000}, {"ph": "X", "pid": 5, "name": "other", "dur": 9}]
    assert startpages.paints(ev) == {(5, "OnPaint"): [2, 6.0]}
