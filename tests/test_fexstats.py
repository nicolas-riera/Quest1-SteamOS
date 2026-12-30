"""tools/headset-dev/fexstats.py: what FEX's own counters say of a PC game's start."""
import importlib.util
from pathlib import Path

import pytest


@pytest.fixture
def m(root):
    spec = importlib.util.spec_from_file_location("fexstats", Path(root) / "tools" / "headset-dev" / "fexstats.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def made(m, threads, version=2, slot=112):
    data = m.HEADER.pack(version, 3, slot, b"FEX-2610", 64, 4096, 0)
    for tid, values in threads:
        data += m.SLOT.pack(0, tid, *[values.get(f, 0) for f in m.FIELDS]).ljust(slot, b"\0")
    return data.ljust(4096, b"\0")


def test_the_counters_of_a_32_bit_program(m):
    assert (m.HEADER.size, m.SLOT.size) == (64, 104)  # FEXCore/Utils/SHMStats.h, version 2; its last 8 bytes are padding
    fex, kind, threads = m.parse(made(m, [(36, {"jit": 192, "kept": 3}), (0, {"jit": 5}), (40, {"smc": 7})]))
    assert (fex, kind, sorted(threads)) == ("FEX-2610", "32-bit", [36, 40])
    assert threads[36]["jit"] == 192 and threads[36]["kept"] == 3 and threads[40]["smc"] == 7


def test_a_file_of_another_version_is_left_alone_and_a_larger_slot_is_read(m):
    assert m.parse(b"") is None and m.parse(made(m, [], version=3)) is None
    assert m.parse(made(m, [(1, {"jit": 1}), (2, {"jit": 2})], slot=128))[2][2]["jit"] == 2


def test_a_thread_that_ended_still_counts(m):
    p = m.Process()
    for threads in ([(1, {"jit": 10}), (2, {"jit": 5})], [(1, {"jit": 20})], [(1, {"jit": 30}), (2, {"jit": 1})]):
        p.add(m.parse(made(m, threads))[2])
    assert p.total()["jit"] == 30 + 5 + 1


def test_a_line_says_how_much_was_kept(m):
    t = dict.fromkeys(m.FIELDS, 0)
    assert "0 kept (0 %)" in m.line(t, 1)
    t.update(jit=38400000, blocks=25, kept=75, notkept=25)
    assert "2.0 s translating" in m.line(t, 19.2e6) and "75 kept (75 %)" in m.line(t, 19.2e6)
