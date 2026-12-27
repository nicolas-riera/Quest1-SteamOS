"""device/q1-hangwatch.py: which threads it reports. The script itself is a loop over the headset's /proc: only that choice is taken out of it."""
import re
from pathlib import Path

from conftest import ROOT

SOURCE = (Path(ROOT) / "device/q1-hangwatch.py").read_text(encoding="utf-8")


def still(cur, prev, reported=None, now=1000.0):
    ns = {}
    exec(re.search(r"def standing_still.*?\n\n\n", SOURCE, re.S)[0], ns)  # noqa: S102, our own source
    return ns["standing_still"](cur, prev, reported or {}, now)


def t(state):
    return ("name", state, 0, 0, 0, 0, 1)


def test_kernel_threads_only_with_a_real_hang():
    """2026-12-27: 150 programs' threads in the log, and not the one of the kernel that they all waited for."""
    idle = {1: t("K"), 10: t("D"), 11: t("D")}
    assert still(idle, idle) == [10, 11]  # some kernel threads idle in D: nothing to say about them
    hang = {**idle, 12: t("D")}
    assert still(hang, hang) == [1, 10, 11, 12]  # theirs first


def test_two_samples_in_a_row_and_once_a_minute():
    d = {10: t("D"), 11: t("D")}
    assert still(d, {10: t("S")}) == []
    assert still(d, d, {10: 950.0, 11: 930.0}) == [11]


def test_the_start_of_a_hang_stays_in_the_log():
    assert re.search(r"^MOST = 24\b", SOURCE, re.M) and "for tid in still[:MOST]:" in SOURCE
