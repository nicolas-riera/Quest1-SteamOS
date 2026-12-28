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


def storage(stats, step=5.0):
    """What Storage says after each of `stats`: (reads done, writes done, requests that wait) of the only disk."""
    now, at = [100.0], [None]
    ns = {"DISKS": ["sda"], "read": lambda path: "%d 0 0 0 %d 0 0 0 %d 0 0" % at[0] if path == "/sys/block/sda/stat" else ""}
    exec(re.search(r"class Storage:.*?\n\n\n", SOURCE, re.S)[0], ns)  # noqa: S102, our own source
    s, out = ns["Storage"](now[0]), []
    for at[0] in stats:
        now[0] += step
        out.append(s.look(now[0])[0])
    return out


def test_a_dead_storage_restarts_the_headset_and_a_slow_one_does_not():
    """Requests that wait and nothing done for a minute: the headset stood still until it was switched off by hand (2026-12-27)."""
    assert storage([(5, 5, 0)] * 30)[-1] == 0  # nothing asked for
    assert storage([(5 + i // 6, 5, 9) for i in range(60)])[-1] < 60  # one request in 30 s
    assert max(storage([(5, 5 + i, 200) for i in range(60)])) == 0
    dead = storage([(5, 5, 9)] * 14)
    assert dead[11] < 60 <= dead[12]
    dead = re.search(r"^DEAD = ([\d.]+)$", SOURCE, re.M)
    assert float(dead[1]) >= 60  # the driver's own limit for a request is 30 s
    loop = SOURCE[SOURCE.index("while True:"):]
    assert re.search(r"if dead >= DEAD:\n(?: {8}.*\n)*? {8}restart\(\)\n", loop)
