"""tools/headset-dev/soak.py: what counts as growing over a long stream. The stream itself needs the headset."""
import importlib.util
import sys
from pathlib import Path

import pytest


@pytest.fixture
def soak(root, monkeypatch):
    folder = Path(root) / "tools" / "headset-dev"
    monkeypatch.syspath_prepend(str(folder))
    spec = importlib.util.spec_from_file_location("soak", folder / "soak.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    yield m
    sys.modules.pop("accept", None)


def run(mb, minutes=60):
    return [(m, {"monado": {"files": 90, "threads": 30, "MB": mb(m), "GPU MB": 100}}) for m in range(minutes)]


def test_a_leak_is_told_by_the_hour(soak):
    grows = [v for v in soak.verdicts(run(lambda m: 200 + 2 * m)) if v[3]]
    assert [(v[0], v[1]) for v in grows] == [("monado", "MB")] and grows[0][2] == pytest.approx(120)


def test_caches_that_fill_at_the_start_are_no_leak(soak):
    assert not [v for v in soak.verdicts(run(lambda m: min(200 + 40 * m, 500) + m % 2)) if v[3]]


def test_too_short_to_say(soak):
    assert soak.verdicts(run(lambda m: 200 + 9 * m, 15)) == []


def test_a_program_that_ended_is_not_counted(soak):
    s = run(lambda m: 200) + [(60, {"vrserver": {"files": 1, "threads": 1, "MB": 1, "GPU MB": 0}})]
    assert {v[0] for v in soak.verdicts(s)} == {"vrserver"}
