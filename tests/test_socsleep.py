"""tools/headset-dev/socsleep.py: who holds the SoC's crystal during a suspend, from the RPM's counters (issue #102).

The "client votes" values are what the RPM's own code wrote when it ran in an emulator (docs/sleep.md, 2026-12-23): votes given
and taken back one by one by the masters, then by a client that is no master (its clock driver)."""
import importlib.util
import types
from pathlib import Path

import pytest

spec = importlib.util.spec_from_file_location(
    "socsleep", Path(__file__).parents[1] / "tools/headset-dev/socsleep.py")
ss = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ss)

# as drivers/soc/qcom/rpm_stats.c and rpm_master_stat.c print them
STATS = ("RPM Mode:vlow\n\t count:%d\ntime in last mode(msec):0\ntime since last mode(sec):900\n"
         "actual last sleep(msec):0\nclient votes: %#010x\n\n"
         "RPM Mode:vmin\n\t count:0\ntime in last mode(msec):0\ntime since last mode(sec):900\n"
         "actual last sleep(msec):0\nclient votes: 0x00000000\n\n")
FIELDS = "xo_accumulated_duration:0x%X\n\txo_count:0x%x\n\tnumshutdowns:0x%x\n\tactive_cores:0x%x\n"
CLOCKS = """[  100.1] Enabled clocks:
[  100.1] \tsnoc_a_clk:1:1 [200000000]
[  100.1] \told_clk:1:1 [1]
[  100.1] Enabled clock count: 2
[  900.1] Enabled clocks:
[  900.1] \tcxo_clk_src_ao:2:2 [19200000]
[  900.1] \tsnoc_clk:1:1 [100000000]
[  900.1] \tcnoc_clk:1:1 [0]
[  900.1] \tsnoc_msmbus_clk:1:1 [100000000] -> snoc_clk:1:1 [100000000]
[  900.1] \tcnoc_msmbus_clk:1:1 [0] -> cnoc_clk:1:1 [0]
[  900.1] \tbimc_a_clk:1:1 [300000000]
[  900.1] \tgcc_x_clk:1:1 [19200000, 1] -> x_clk_src:1:1 [19200000, 1] -> cxo_clk_src_ao:2:2 [19200000]
[  900.1] Enabled clock count: 7
[  900.2] resumed
"""


def masters(**xo):
    # a master that was never started: only active_cores is set (SLPI and SPSS on the Quest 1)
    return "".join(n + "\n\tshutdown_req:0x0\n\t" + FIELDS % (xo.get(n, (0, 0)) + (0, 1)) + "\t\tcore0\n" for n in ss.MASTERS)


@pytest.mark.parametrize("votes, newest", [
    (0x00000001, ("APSS",)),
    (0x00010307, ("APSS", "MPSS", "ADSP")),
    (0x07030100, ()),
    (0x01000109, ("APSS", "SLPI")),
    (0x00010929, ("APSS", "SLPI", "SPSS")),
    (0x01038180, (ss.CLOCKS,)),
])
def test_votes(votes, newest):
    assert ss.decode_votes(votes)[0] == newest


def test_the_states_come_newest_first():
    assert ss.decode_votes(0x07030100) == [(), ("APSS",), ("APSS", "MPSS"), ("APSS", "MPSS", "ADSP")]


def test_the_kernels_files():
    s = ss.parse_stats(STATS % (3, 0x81808100))
    assert s["vlow"] == {"count": 3, "msec": 0, "votes": 0x81808100} and s["vmin"]["count"] == 0
    m = ss.parse_masters(masters(APSS=(0x1000, 2)))
    assert list(m) == list(ss.MASTERS)
    assert m["APSS"]["xo_accumulated_duration"] == 0x1000 and m["APSS"]["xo_count"] == 2
    assert m["SLPI"]["active_cores"] == 1


def test_only_the_votes_that_count_asleep():
    # the last list only; not the awake-only clocks, not a bus voted at 0
    assert ss.sleep_votes(ss.parse_clocks(CLOCKS)) == {"snoc_clk": (100000000, ["snoc_msmbus_clk"])}
    assert ss.parse_clocks("nothing here") == []


@pytest.mark.parametrize("asleep, deep, said", [
    ([(ss.CLOCKS,), ("MPSS", ss.CLOCKS)], False, "held by: " + ss.CLOCKS),
    ([("ADSP", "SLPI"), ("SLPI",)], False, "held by: SLPI"),
    ([("ADSP",), ("MPSS",)], False, "nobody held the XO all along"),
    ([], False, "not known"),
    ([()], True, "reached vlow/vmin"),
])
def test_verdict(asleep, deep, said):
    assert said in ss.verdict(asleep, deep)


def test_a_suspend_is_reported_and_the_switch_put_back(tmp_path, monkeypatch):
    dbg = tmp_path / "debug"
    (dbg / "clk").mkdir(parents=True)
    (dbg / "clk/debug_suspend").write_text("0\n")
    (dbg / "rpm_stats").write_text(STATS % (0, 0x03010301))
    (dbg / "rpm_master_stats").write_text(masters())
    clock = {"mono": 100.0, "asleep": 0.0}

    def tick(s):
        assert (dbg / "clk/debug_suspend").read_text() == "1"
        clock["mono"] += s
        if clock["mono"] > 101 and not clock["asleep"]:  # one suspend of 60 s, a bus clock still voted
            clock["asleep"] = 60.0
            (dbg / "rpm_stats").write_text(STATS % (0, 0x03818081))
            (dbg / "rpm_master_stats").write_text(masters(APSS=(59 * ss.TICKS, 1)))

    monkeypatch.setattr(ss, "DEBUG", str(dbg))
    monkeypatch.setattr(ss, "time", types.SimpleNamespace(
        CLOCK_BOOTTIME=7, monotonic=lambda: clock["mono"], sleep=tick,
        clock_gettime=lambda c: clock["mono"] + clock["asleep"]))
    monkeypatch.setattr(ss.signal, "signal", lambda *a: None)
    monkeypatch.setattr(ss.subprocess, "run", lambda *a, **k: types.SimpleNamespace(stdout=CLOCKS))
    out = tmp_path / "out.txt"
    ss.sleep(str(out), 2, 1)
    text = out.read_text()
    assert "suspend 1: 60 s" in text and "held by: bus clocks" in text
    assert "APSS  XO given up 1 times, 59.0 s of 60.0" in text
    assert "snoc_clk 100000000 Hz, used by: snoc_msmbus_clk" in text
    assert "time is up" in text  # only one of the two suspends came: it does not wait for ever
    assert (dbg / "clk/debug_suspend").read_text().strip() == "0"
