"""fakelogd's controller list (device/fakelogd.py, /run/q1track/controllers): the device type as the 4th column, one
controller a hand (a Quest 2 one paired in place of a Quest 1 one takes its line)."""
import re
from pathlib import Path

from conftest import ROOT

LINE = "Syncboss input %s hardware type %d, subtype %d, revision %s"
Q1L, Q1R, Q2L = "1111111111111111", "2222222222222222", "3333333333333333"


def load():
    text = (Path(ROOT) / "device" / "fakelogd.py").read_text(encoding="utf-8")
    code = re.search(r"^input_re = .*?(?=^def battery)", text, re.S | re.M).group(0)
    out = []
    mod = {"re": re, "CTL": "x"}
    exec(code, mod)
    mod["write_atomic"] = lambda path, lines: out.append("".join(lines))  # no file
    return mod["controller"], out


def test_types_and_hands():
    controller, out = load()
    controller(LINE % (Q1L, 2, 1, "0x08"))
    controller(LINE % (Q1R, 2, 2, ""))
    assert out[-1] == "%s 1 1 2\n%s 2 0 2\n" % (Q1L, Q1R)
    n = len(out)
    controller(LINE % (Q1L, 2, 1, "0x08"))  # nothing new, nothing written
    assert len(out) == n


def test_replaced_once_the_new_one_connects():
    controller, out = load()
    controller(LINE % (Q1L, 2, 1, "0x08"))
    controller(LINE % (Q1R, 2, 2, "0x08"))
    controller(LINE % (Q2L, 4, 1, ""))  # paired, not connected yet: the old one stays
    assert out[-1] == "%s 1 1 2\n%s 2 1 2\n%s 1 0 4\n" % (Q1L, Q1R, Q2L)
    controller(LINE % (Q2L, 4, 1, "0x08"))
    assert out[-1] == "%s 2 1 2\n%s 1 1 4\n" % (Q1R, Q2L)
    # both still paired for the left hand: listed again beside it, and they stay, whatever the order of the lines
    for _ in range(2):
        controller(LINE % (Q1L, 2, 1, "0x08"))
        controller(LINE % (Q2L, 4, 1, "0x08"))
    assert out[-1] == "%s 1 1 2\n%s 2 1 2\n%s 1 1 4\n" % (Q1L, Q1R, Q2L)


def test_the_made_up_one_beside_the_real_ones():
    """The Touch controller a WMR one is for Meta's tracking (q1vtouch_model.h): it takes no real one's line, nor a real one its."""
    model = (Path(ROOT) / "src" / "q1wmr" / "q1vtouch_model.h").read_text(encoding="utf-8")
    base = int(re.search(r"Q1VTOUCH_ID_BASE (0x[0-9a-f]+)ull", model).group(1), 16)
    ours = "%016x" % (base + 1)
    controller, out = load()
    controller(LINE % (Q1L, 2, 1, "0x08"))
    controller(LINE % (ours, 2, 1, ""))
    controller(LINE % (Q1L, 2, 1, ""))
    controller(LINE % (ours, 2, 1, "0x08"))  # connected for the first time
    assert out[-1] == "%s 1 0 2\n%s 1 1 2\n" % (Q1L, ours)
    controller(LINE % (Q2L, 4, 1, "0x08"))  # a real one's first connection takes the other real one's line alone
    assert out[-1] == "%s 1 1 4\n%s 1 1 2\n" % (Q2L, ours)


def test_a_controller_with_an_old_firmware_is_listed():
    """Meta's library drops the data of one whose firmware is older than its own (issue #267): it connected and did nothing, without a word."""
    text = (Path(ROOT) / "device" / "fakelogd.py").read_text(encoding="utf-8")
    out, mod = [], {"re": re}
    exec(re.search(r"^FIRMWARE = .*?(?=^def handle)", text, re.S | re.M).group(0), mod)
    mod["write_atomic"] = lambda path, lines: out.append("".join(lines))
    line = "Controller 11111111xxxxxxxx firmware version mismatch.  Expected: 1.17.2, Actual: %s"  # libsyncboss.so's words
    mod["firmware"](line % "1.14.2")
    mod["firmware"](line % "1.14.2")
    assert out == ["11111111 1.14.2\n"]
    mod["firmware"]("Controller 22222222xxxxxxxx SPL version mismatch.  Expected: 1.0.0, Actual: 0.9.0")  # (another part's)
    mod["firmware"]((line % "1.18.0").replace("11111111", "33333333"))  # newer: Horizon OS has nothing to update
    assert len(out) == 1
    mod["firmware"]("Controller 11111111xxxxxxxx version mismatch ignored.")
    assert out[-1] == ""
    # one that libq1jedi takes: both lines at each connection, never left in the list; back in it if its data makes no sense
    for words in (line % "1.14.2", "Controller 11111111xxxxxxxx version mismatch ignored."):
        mod["firmware"](words)
    assert out[-1] == "" and mod["old_firmware"] == {}
    mod["firmware"](line % "1.14.2")
    assert out[-1] == "11111111 1.14.2\n"
    assert "\n    if 'version mismatch' in msg:\n        firmware(msg)\n" in text[text.index("def handle"):]
