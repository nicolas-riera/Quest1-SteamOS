"""fakelogd (device/fakelogd.py): a line that only differs by its numbers is written once in REPEAT seconds."""
import re
from pathlib import Path

from conftest import ROOT


def load():
    text = (Path(ROOT) / "device" / "fakelogd.py").read_text(encoding="utf-8")
    code = re.search(r"^REPEAT, SEEN_MAX = .*?^    return more\n", text, re.S | re.M).group(0)
    mod = {"re": re}
    exec(code, mod)
    return mod


def test_repeats_left_out_then_counted():
    m = load()
    assert m["repeat"]("CT", "frame 12 late by 3.5 ms", 0.0) == ""
    for i in range(1, 50):
        assert m["repeat"]("CT", "frame %d late by %d.5 ms" % (i, i), float(i)) is None
    assert m["repeat"]("CT", "frame 99 late by 1.0 ms", 100.0) is None
    assert m["repeat"]("other", "frame 99 late by 1.0 ms", 100.0) == ""
    assert m["repeat"]("CT", "something else", 100.0) == ""
    assert "more like it in 700 s" in m["repeat"]("CT", "frame 1 late by 2.0 ms", 700.0)


def test_memory_is_bounded():
    m = load()
    for i in range(5000):
        m["repeat"]("t%d" % i, "x", 0.0)
    assert len(m["seen"]) <= m["SEEN_MAX"]


def test_the_journal_uses_it():
    text = (Path(ROOT) / "device" / "fakelogd.py").read_text(encoding="utf-8")
    assert "more = repeat(tag, msg, now)" in text
