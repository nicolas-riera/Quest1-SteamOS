"""Shared memory read while another process writes it (a sequence number, odd during a write): on the headset's arm64 the
second read of the number may overtake the reads of the data unless a fence stands between them, and the data's writes
may overtake the first write of the number the same way. An x86 PC never shows it."""
import re
from pathlib import Path

import pytest

FENCE = "__atomic_thread_fence("
# file: how many times it reads such data (each: the number, the data, a fence, the number again)
READERS = {
    "src/steamvr-quest1/camera.cpp": 2, "src/steamvr-quest1/wmr.cpp": 2, "src/steamvr-quest1/driver_quest1.cpp": 1,
    "src/q1wmr/q1wmrd.cpp": 1, "src/q1wmr/q1vtouch_shm.h": 1, "src/q1wmr/q1vtouch_hal_shm.h": 1, "src/q1track/q1wmrhal.h": 1,
    "src/q1track/q1engines_head.c": 1, "src/camtap/ptprovider.cpp": 3, "src/camtap/camoverlay.cpp": 1,
    "src/camtap/q1_trackedcam_shim.cpp": 1, "src/camtap/camtap.c": 1,
    "src/monado/src/xrt/drivers/quest1/quest1_hmd.c": 1,
}


@pytest.mark.parametrize("path", sorted(READERS))
def test_readers_fence_before_the_second_look(root, path):
    lines = (Path(root) / path).read_text(encoding="utf-8").splitlines()
    again = [i for i, l in enumerate(lines)
             if re.search(r"seq, __ATOMIC_(ACQUIRE|RELAXED)\)\s*(==|!=)", l) or "s1 = __atomic_load_n(" in l]
    assert len(again) == READERS[path], "a reader more or less: update READERS"
    for i in again:
        assert any(FENCE in l for l in lines[i - 2:i]), "%s:%d" % (path, i + 1)


def test_writers_fence_after_making_the_number_odd(root):
    for path, count in (("src/steamvr-quest1/camera.cpp", 2), ("src/steamvr-quest1/wmr.cpp", 1), ("src/steamvr-quest1/controllers_xr.cpp", 0),
                        ("src/steamvr-quest1/driver_quest1_hmd.cpp", 1), ("src/q1wmr/q1wmrd.cpp", 1), ("src/q1track/q1wmrhal.c", 1)):
        lines = (Path(root) / path).read_text(encoding="utf-8").splitlines()
        odd = [i for i, l in enumerate(lines) if re.search(r"__atomic_store_n\(&\S*seq, [^;]*(\| 1|\+ 1), .*\);", l)
               and FENCE in lines[i + 1]]
        assert len(odd) == count, (path, odd)
