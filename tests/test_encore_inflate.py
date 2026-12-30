"""What a game unpacks through Android's zlib is unpacked by zlib-ng (src/questgames/files/src/runtime/hle/libz/fast_inflate.h): the same as zlib in
1380 cases, where a built engine has the two libraries (ENCORE_TREE, else WSL's usual one)."""
import platform
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT
from test_encore_apk import engine_tree

LIBZ = Path(ROOT) / "src/questgames/files/src/runtime/hle/libz"


def test_every_name_goes_to_the_same_library():
    """A stream made by one library and read by the other would be a crash: all of the inflate family, but inflateBack's own streams."""
    h, c = (LIBZ / "fast_inflate.h").read_text(encoding="utf-8"), (LIBZ / "fast_inflate.cpp").read_text(encoding="utf-8")
    names = set(re.findall(r"^#define (\w+) quick_\1$", h, re.M))
    assert names == {"inflate", "uncompress2"} | {"inflate" + n for n in (
        "Init_", "Init2_", "End", "Reset", "ResetKeep", "Reset2", "SetDictionary", "GetDictionary", "Prime", "Sync", "SyncPoint", "Undermine",
        "Validate", "Copy", "GetHeader", "Mark", "CodesUsed")}
    assert {"zng_" + n.rstrip("_") for n in names} == set(re.findall(r"\bzng_(?:inflate|uncompress2)\w*(?=\()", c))
    patch = (Path(ROOT) / "src/questgames/patches/53-fast-inflate.patch").read_text(encoding="utf-8")
    assert patch.count('+#include "hle/libz/fast_inflate.h"') == 2  # 64-bit games' and 32-bit ones'


def test_the_same_comes_out(tmp_path):
    tree = engine_tree()
    here = platform.machine() == "aarch64"
    gxx, qemu = "g++" if here else "aarch64-linux-gnu-g++", [] if here else [shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")]
    if not tree or not shutil.which(gxx) or not all(qemu):
        pytest.skip("needs a built engine, an arm64 compiler and qemu-aarch64")
    deps = tree / "deps"
    subprocess.run([gxx, "-std=c++20", "-O2", "-static", "-I" + str(LIBZ.parents[1]), *("-I" + str(deps / d) for d in ("venture_zlib_ng-build", "zlib-src", "zlib-build")),
                    "-o", tmp_path / "t", Path(ROOT) / "src/questgames/test/fast_inflate_test.cpp", LIBZ / "fast_inflate.cpp",
                    deps / "venture_zlib_ng-build/libz-ng.a", deps / "zlib-build/libz.a"], check=True, timeout=120)
    r = subprocess.run([*qemu, tmp_path / "t"], capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and "the same as zlib" in r.stdout, r.stdout + r.stderr
