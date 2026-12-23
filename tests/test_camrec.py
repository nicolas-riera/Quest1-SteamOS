"""tools/headset-dev/camrec.py: the tracking cameras' pictures stay in RAM, each frame set once."""
import importlib.util
import os
from pathlib import Path

import pytest

spec = importlib.util.spec_from_file_location("camrec", Path(__file__).parents[1] / "tools/headset-dev/camrec.py")
camrec = importlib.util.module_from_spec(spec)
spec.loader.exec_module(camrec)


def test_only_in_ram(tmp_path):
    with pytest.raises(ValueError):
        camrec.record(str(tmp_path / "rec"), 1, lambda: [], lambda s: None)
    assert not (tmp_path / "rec").exists()


def test_each_whole_frame_set_once(tmp_path, monkeypatch):
    monkeypatch.setattr(camrec.os.path, "realpath", lambda p: "/dev/shm/x")
    seen = iter([[], [(5, 0)], [(5, 0)], [(6, 1)], [(7, 2)], [(8, 3)]])
    sets = {0: (5, 15, 2, 1, [b"ab", b"cd", b"ef", b"gh"]), 1: None, 2: (7, 7, 2, 1, [b"ab", b"cd", b"ef", b""]),
            3: (8, 15, 2, 1, [b"AB", b"CD", b"EF", b"GH"])}  # overwritten while read; a camera missing
    folder = str(tmp_path / "rec")
    assert camrec.record(folder, 2, lambda: next(seen), sets.get) == 2
    assert [Path(folder, n).read_bytes() for n in sorted(os.listdir(folder))] == [b"abcdefgh", b"ABCDEFGH"]
