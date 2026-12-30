"""Encore's engine, a descriptor set that a game never binds (#294): src/questgames/files/src/runtime/hle/vulkan/bound_sets.cpp itself, on Mesa's
software Vulkan driver. What it does is in src/questgames/test/bound_sets_test.cpp; here are its words, and that without it the test fails."""
import glob
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

from conftest import ROOT

GAMES = Path(ROOT, "src/questgames")


@pytest.fixture(scope="module")
def program(tmp_path_factory):
    headers = Path(os.environ.get("Q1_SDK_DIR", "")) / "Vulkan-Headers/include"
    if sys.platform != "linux" or not (headers.is_dir() or Path("/usr/include/vulkan/vulkan.h").exists()):
        pytest.skip("needs Linux and the public Vulkan headers (Q1_SDK_DIR)")
    icd = sorted(glob.glob("/usr/share/vulkan/icd.d/lvp_icd*.json"))
    if not icd or not glob.glob("/usr/lib/*/libvulkan.so.1"):
        pytest.skip("needs a Vulkan loader and Mesa's lavapipe (mesa-vulkan-drivers)")
    exe = tmp_path_factory.mktemp("sets") / "sets"
    include = ["-I" + str(d) for d in (GAMES / "test", GAMES / "files/src/runtime", GAMES / "files/src", *([headers] if headers.is_dir() else []))]
    subprocess.run(["g++", "-std=c++20", "-O1", "-w", *include, "-o", exe, GAMES / "test/bound_sets_test.cpp",
                    GAMES / "files/src/runtime/hle/vulkan/bound_sets.cpp", "-ldl"], check=True)
    return exe, dict(os.environ, VK_ICD_FILENAMES=icd[0])


def test_a_set_that_nobody_bound(program):
    exe, env = program
    run = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=120)
    assert run.returncode == 0 and run.stdout.endswith("OK\n"), run.stdout + run.stderr
    said = dict(re.findall(r"^-- (.*)\n((?:(?!-- ).*\n)*)", run.stdout, re.M))
    every = run.stdout[:run.stdout.index("-- sets, then")]
    # the pipeline, the set, its bindings and what the shaders take them for; once, though it happened twice
    assert every.count("WARNING") == 1
    line = re.search(r"WARNING Compute pipeline 0x\w+ \(layout 0x\w+\) reads set 1 \((.*)\), which the game had not bound up to the end of the "
                     r"recording: stand-ins are there", every).group(1)
    assert "0 uniform buffer, 1 uniform buffer with an offset" in line and "4 image with sampler (2D) x3, 5 image with sampler (2D, layers)" in line
    # a game that binds all that its shaders read, in either order, is not named, nor is a set of its layout that they do not read
    assert "WARNING" not in said["sets, then the pipeline"]
    assert "not bound" not in said["the pipeline, then sets"] and "set 2" not in run.stdout
    # sets for the pipeline that comes are no fault of the one before
    assert "not compatible" not in said["sets for the next pipeline, whose layout is another"]
    assert "reads set 0 (0 storage buffer), bound by the game for a pipeline layout that is not compatible" in said["a set of a layout that is not compatible"]
    assert "no stand-in for set 1 (0 image with sampler (2D)), if the game does not bind it: the game destroyed" in said["what cannot be had"]


def test_without_stand_ins_the_same_shaders_end_the_program(program):
    """What the engine did until now on a driver without nullDescriptor: a line in the log."""
    exe, env = program
    run = subprocess.run([exe], env=dict(env, VENTURE_VULKAN_UNBOUND_SETS="log"), capture_output=True, text=True, timeout=120)
    assert run.returncode != 0 and not run.stdout.endswith("OK\n")
