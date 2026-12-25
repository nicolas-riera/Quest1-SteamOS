"""tools/headset-dev/roomview-black.py: the counts of blacks and late pictures, from vrcompositor's two times as it would leave them."""
import importlib.util
from pathlib import Path

import pytest


@pytest.fixture
def tool(root):
    s = importlib.util.spec_from_file_location("roomview_black", Path(root) / "tools/headset-dev/roomview-black.py")
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


def play(taken, until, frame=0.030, start=100.0, limit=0.2):
    """vrcompositor's frames: it takes what came, then forgets when the room view appeared past the limit"""
    appeared = took = now = 0.0
    while now < until:
        came = [t for t in taken if t <= now]
        if came and (not took or came[-1] > play.last):
            play.last, took = came[-1], now + 1
            appeared = appeared or took
        elif took and now + 1 - took > limit:
            appeared = 0.0
        yield now + start, appeared, took, True, "2100 2100", now + 0.03 - came[-1] if came else 0
        now += frame


def test_a_late_picture_is_seen_before_the_black_it_makes(tool):
    said = []
    play.last = -1
    pictures = [i * 0.04 for i in range(25)] + [1.4 + i * 0.04 for i in range(25)]
    r = tool.follow(play(pictures, 2.4), lambda what, now, text: said.append(what))
    assert said == ["BLACK", "late", "back"] or said == ["BLACK", "back", "late"]
    assert len(r["blacks"]) == 1 and r["late"] == 1 and 0.1 < r["blacks"][0] < 0.4 and not r["black_now"]
    assert 0.4 < r["gaps"][-1] < 0.5
    assert 0.03 <= r["ages"][len(r["ages"]) // 2] < 0.08 and 0.4 < r["ages"][-1] < 0.5 and 0 < r["dark"] < len(r["ages"]) / 5


def test_turned_off_and_on_again_is_no_black(tool):
    play.last = -1
    seen = list(play([i * 0.04 for i in range(25)], 1.0)) + [(101.0 + i * 0.03, 1.9, 1.96, False, "", 1) for i in range(20)]
    seen += [(101.6, 1.9, 1.96, True, "", 0.05), (101.63, 0.0, 1.96, True, "", 0.05), (101.66, 2.66, 2.66, True, "", 0.05), (101.69, 2.66, 2.66, True, "", 0.05)]
    r = tool.follow(seen, lambda *a: pytest.fail(str(a)))
    assert not r["blacks"] and not r["black_now"] and r["switched"] == 1


def test_pictures_in_time_and_the_room_view_off_say_nothing(tool):
    play.last = -1
    r = tool.follow(play([i * 0.04 for i in range(60)], 2.4), lambda *a: pytest.fail(str(a)))
    assert not r["blacks"] and not r["late"] and r["on"] > 2
    r = tool.follow(((t, a, k, False, s, g) for t, a, k, _, s, g in play([0.0], 2.4)), lambda *a: pytest.fail(str(a)))
    assert not r["blacks"] and r["on"] == 0
