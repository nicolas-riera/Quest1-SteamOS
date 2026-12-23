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
