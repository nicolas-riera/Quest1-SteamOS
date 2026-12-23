"""tools/headset-dev/hz90.py: what it makes of the signals it polls (the panels themselves are the headset's)."""
import importlib.util
import os
import random


def tool(root):
    spec = importlib.util.spec_from_file_location("hz90", os.path.join(root, "tools", "headset-dev", "hz90.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_rate_and_phase_from_polled_timestamps(root):
    hz90, rnd = tool(root), random.Random(1)
    real = 11139200
    vsync = [5 * 10**9 + i * real + rnd.randint(-20000, 20000) for i in range(900)]
    te = [v + 3000000 for v in vsync]
    # each is read several times; the script is not run for 60 ms now and then
    polled = [v for i, v in enumerate(vsync) if i % 100 > 5 for _ in range(4)]
    rate, period, spread = hz90.periods(polled)
    assert abs(rate - 1e9 / real) < 0.02 and abs(period - real) < 40000 and spread < 60000
    assert abs(hz90.phase(te, vsync, period) - 3.0) < 0.05
    assert hz90.periods([7] * 1000) is None  # a signal that stopped
    assert hz90.phase([0], vsync, period) is None


def test_underruns_of_both_panels(root):
    stat = "mdp:\nintf3: play: 00000000 \tvsync: 00045940 \tunderrun: 00000003\nintf2: play: 0 \tvsync: 0 \tunderrun: 00000014\n"
    assert tool(root).underruns(stat) == 17
