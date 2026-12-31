"""A game that writes into memory that it has freed goes on, as on Android (src/questgames/files/cmake/mimalloc.patch, docs/quest-games.md, "Written
after it was freed"): Oculus First Contact ended by it once in five starts (issue #295)."""
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from conftest import ROOT
from test_encore_apk import engine_tree

GAMES = Path(ROOT) / "src/questgames"


def test_the_engine_is_built_with_it():
    cmake = (GAMES / "files/CMakeLists.txt").read_text(encoding="utf-8")
    mimalloc = cmake[cmake.index("from_github(mimalloc "):]
    mimalloc = mimalloc[:mimalloc.index('mimalloc.patch")') + 20]
    # another patch has to unpack the archive anew: it does not fit the source that the one before changed
    assert "PATCH_COMMAND patch -p1" in mimalloc and 'DOWNLOAD_NAME "mimalloc-${mimalloc_patch}.tar.gz"' in mimalloc
    assert cmake.index("file(SHA256 ") < cmake.index("from_github(mimalloc ")
    patch = (GAMES / "files/cmake/mimalloc.patch").read_text(encoding="utf-8")
    # nothing is handed out that is smaller than what a free block holds: by mimalloc, and faster by the engine
    assert re.search(r"^\+  if \(size < sizeof\(mi_block_t\)\)", patch, re.M)
    engine = (GAMES / "patches/60-written-blocks.patch").read_text(encoding="utf-8")
    assert "constexpr std::uint64_t kLeast = 16;" in engine and engine.count("+    tell_of_written_blocks();") == 2


def test_it_goes_on_and_loses_nothing(tmp_path):
    tree = engine_tree()
    source = tree and tree / "deps/mimalloc-src"
    if not (source and shutil.which("g++") and "next_inverted" in (source / "include/mimalloc/types.h").read_text(encoding="utf-8")):
        pytest.skip("needs a built engine")
    flags = ["-O2", "-DNDEBUG", "-DMI_SEGMENT_SHIFT=22", "-I" + str(source / "include")]
    subprocess.run(["gcc", *flags, "-c", source / "src/static.c", "-o", tmp_path / "m.o"], check=True, timeout=120)
    subprocess.run(["g++", "-std=c++20", *flags, GAMES / "test/late_write_test.cpp", tmp_path / "m.o", "-o", tmp_path / "t", "-lpthread"], check=True, timeout=120)
    for _ in range(5):
        r = subprocess.run([tmp_path / "t"], capture_output=True, text=True, timeout=60)
        assert r.returncode == 0 and "all go on" in r.stdout, r.stdout[-400:]
