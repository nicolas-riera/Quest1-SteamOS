"""tools/headset-dev/multimodal_try.py (issue #177): the camera mux configuration it makes, and what it reads."""
import importlib.util
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import pytest


@pytest.fixture
def m(root):
    spec = importlib.util.spec_from_file_location("multimodal_try",
                                                  Path(root) / "tools" / "headset-dev" / "multimodal_try.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def modes():
    """A made-up configuration with the keys the tool relies on."""
    def mode(kinds, consumers):
        return {"frameConfiguration": kinds, "consumerToFrameTypesMap": consumers}

    return {"default": mode(["HEADSET", "CONTROLLER"], {"ConstellationTrackingEngine": ["CONTROLLER"],
                                                        "InsideOutTrackingEngine": ["HEADSET"]}),
            "HandTracking": mode(["HEADSET", "HAND"], {"HandTrackingEngine": ["HAND"]}),
            "HandTrackingUseIOT": mode(["HEADSET", "HAND"], {"HandTrackingEngine": ["HAND", "HEADSET"]})}


def test_the_hands_modes_become_the_default_one_with_hands(m):
    before = modes()
    made = m.multimodal_config(before)
    assert made["default"] == modes()["default"] and before == modes()
    for name in ("HandTracking", "HandTrackingUseIOT"):
        assert made[name]["frameConfiguration"] == ["HEADSET", "CONTROLLER"]
        assert made[name]["consumerToFrameTypesMap"] == {"ConstellationTrackingEngine": ["CONTROLLER"],
                                                         "InsideOutTrackingEngine": ["HEADSET"],
                                                         "HandTrackingEngine": ["HEADSET"]}


def test_another_configuration_is_refused(m):
    other = modes()
    other["default"]["frameConfiguration"] = ["HEADSET"]
    with pytest.raises(ValueError):
        m.multimodal_config(other)
    other = modes()
    del other["HandTrackingUseIOT"]
    with pytest.raises(ValueError):
        m.multimodal_config(other)


def test_log_lines(m):
    log = ("q1handsd: mode 1 enabled 1 head_valid 1 ctl in use 0 connected 1 1 in hand 0 0"
           " | L tracked 1 status 2 age 41 ms 28.0/s | R tracked 0 status 4 age 40 ms 0.0/s\n"
           "q1handsd: mode 0 enabled 0 head_valid 1 ctl in use 1 connected 1 1 in hand 0 0"
           " | L tracked 0 status 0 age 9000 ms 5.0/s | R tracked 0 status 0 age 9000 ms 5.0/s\n")
    assert m.hands_rates(log) == (28.0, 0.0, 1)
    head = "q1trackd: 4990/5000 head samples valid, status f, pos [0 0 0]\n"
    assert m.head_valid(head + head) == (9980, 10000, ["f"])


def test_ring_header(m):
    header = struct.pack("<6IIi", 0x52433151, 1, 0, 4, 0, 0, 1234, 0)[:28]
    assert m.ring_count(header) == 1234 and m.ring_count(b"\0" * 28) is None


def test_pose_offsets_are_the_c_structure_s(m, root, tmp_path):
    cc = shutil.which("gcc") or shutil.which("cc")
    if not cc or not sys.platform.startswith("linux"):
        pytest.skip("needs a Linux C compiler")
    src = tmp_path / "o.c"
    src.write_text('#include <stddef.h>\n#include <stdio.h>\n#include "q1track_shm.h"\n'
                   'int main(void){printf("%zu %zu %zu %zu %zu",offsetof(struct q1track_shm,head),'
                   'offsetof(struct q1track_shm,controller[0]),offsetof(struct q1track_shm,controller[1]),'
                   'offsetof(struct q1track_controller,pose),offsetof(struct q1track_controller,connected));}\n')
    exe = tmp_path / "o"
    subprocess.run([cc, "-I", str(Path(root) / "src" / "q1track"), str(src), "-o", str(exe)], check=True)
    head, left, right, pose, connected = map(int, subprocess.check_output([str(exe)]).split())
    assert m.POSE_AT == {"head": head, "left": left + pose, "right": right + pose}
    assert m.CONNECTED_AT == {"left": left + connected, "right": right + connected}
    assert m.SHM_BYTES == right + (right - left)
