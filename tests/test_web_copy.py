"""The pages of SteamVR's web helper, copied by the layer in pieces and only where they changed (src/vklayer-steamvr/quest1_webcopy.c): the whole
layer on a PC's software driver, under a program that copies as the web helper does and reads each texture back."""
import glob
import json
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

LAYER = "src/vklayer-steamvr"


@pytest.fixture(scope="module")
def built(tmp_path_factory):
    """(the folder with the layer and its manifest, the program under the web helper's name and under another, the environment)"""
    sdk = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers" / "include"
    if not sys.platform.startswith("linux") or not (sdk / "vulkan/vulkan.h").exists():
        pytest.skip("needs Linux and Q1_SDK_DIR with the public Vulkan headers")
    icd = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))
    loader = sorted(glob.glob("/usr/lib/*/libvulkan.so.1"))
    if not icd or not loader:
        pytest.skip("needs a Vulkan loader and Mesa's lavapipe (mesa-vulkan-drivers)")
    at = tmp_path_factory.mktemp("webcopy")
    src = Path(ROOT) / LAYER
    mdp = Path(ROOT) / "src/monado/src/xrt/compositor/main"
    so = at / "layer.so"
    for args in (["-fPIC", "-shared", "-fvisibility=hidden", "-w", "-o", so, src / "quest1_compat.c", "-I%s" % mdp, "-I%s" % (mdp / "msm"), "-lpthread",
                  "-lm", "-ldl"], ["-o", at / "vrwebhelper", src / "test_webcopy_gpu.c", loader[0]]):
        r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I%s" % sdk, *map(str, args)], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr[-3000:]
    os.link(at / "vrwebhelper", at / "another")
    manifest = json.loads((src / "VkLayer_quest1_steamvr_compat.json").read_text(encoding="utf-8"))
    manifest["layer"]["library_path"] = str(so)
    (at / "layer.json").write_text(json.dumps(manifest), encoding="utf-8")
    env = dict(os.environ, VK_DRIVER_FILES=icd[0], VK_ICD_FILENAMES=icd[0], LP_NUM_THREADS="2", HOME=str(at))
    return at, dict(env, VK_LAYER_PATH=str(at), VK_INSTANCE_LAYERS=manifest["layer"]["name"], QUEST1_STEAMVR_COMPAT="1"), env


def run(at, env, name, *args):
    r = subprocess.run([str(at / name), *args], capture_output=True, text=True, timeout=120, env=env)
    if r.returncode == 77:
        pytest.skip("no Vulkan device")
    assert r.returncode == 0, r.stdout[-2000:] + r.stderr[-2000:]
    return r.stderr


@pytest.mark.parametrize("forget", [[], ["forget"]])
def test_the_picture_is_the_same_and_less_is_copied(built, forget):
    at, env, plain = built
    assert "web page" not in run(at, plain, "vrwebhelper", "60", *forget)
    said = re.findall(r"web page: (\d+) copies in [\d.]+ s, (\d+) pieces, ([\d.]+)% of the pixels", run(at, env, "vrwebhelper", "60", *forget))
    assert sum(int(c) for c, _, _ in said) == 60  # every copy was the layer's
    assert sum(int(n) for _, n, _ in said) > 60  # in pieces
    assert all(0 < float(p) < 50 for _, _, p in said)  # and not the whole page each time


def test_another_program_keeps_its_copies(built):
    at, env, _ = built
    assert "web page" not in run(at, env, "another", "6")
