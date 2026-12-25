"""Shared helpers for the unit tests (python3 -m pytest, from the repository root).

The tests run on any PC (Linux, macOS, Windows), without the headset: Python code is imported from its folder, native code (C, C++)
is built from Python with the host's compiler and run there. A test that needs a tool the PC lacks (gcc, g++) is
skipped, not failed. Nothing here touches a headset, adb or fastboot.
"""
import ctypes
import os
import shutil
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "installer"))


DISKS = ("ext4", "btrfs", "xfs", "f2fs", "overlay")


def sync_disks():
    """os.sync() for the file systems of a disk or an image that this process sees, one by one."""
    libc = ctypes.CDLL(None, use_errno=True)
    with open("/proc/self/mounts") as f:
        points = [x.split()[1].encode().decode("unicode_escape") for x in f if x.split()[2] in DISKS]
    for at in points:
        try:
            fd = os.open(at, os.O_RDONLY)
        except OSError:
            continue
        libc.syncfs(fd)
        os.close(fd)


@pytest.fixture(autouse=True)
def no_global_sync(monkeypatch):
    """The installer ends its steps with os.sync(), which waits for every file system of the PC, those of others too: one FUSE
    mount without an answer, and the run stood still for good (2026-12-25, in WSL: a dozen of them, unkillable)."""
    if sys.platform == "linux":
        monkeypatch.setattr(os, "sync", sync_disks)


@pytest.fixture
def root():
    return ROOT


def find_compiler(lang):
    """The host's C or C++ compiler (gcc/g++, cc/c++, clang/clang++), or None."""
    names = ("g++", "c++", "clang++") if lang == "c++" else ("gcc", "cc", "clang")
    return next((p for p in map(shutil.which, names) if p), None)


@pytest.fixture
def build_native(tmp_path):
    """build_native(source_text, lang="c++", flags=()) -> path of the built program, from source text the test
    makes (often parts of the repository's own files, so that the code tested is the code shipped). The test is
    skipped when the PC has no compiler."""

    def build(text, lang="c++", flags=()):
        cc = find_compiler(lang)
        if not cc:
            pytest.skip("no %s compiler on this PC" % lang.upper())
        src = tmp_path / ("t.cpp" if lang == "c++" else "t.c")
        src.write_text(text, encoding="utf-8")  # the sources hold non-ASCII text; a Windows default is not UTF-8
        out = tmp_path / ("t.exe" if os.name == "nt" else "t")
        std = "-std=gnu++17" if lang == "c++" else "-std=gnu11"  # gnu: M_PI etc. on MinGW and strict libcs
        r = subprocess.run([cc, std, "-O2", "-o", str(out), str(src), *flags], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        return str(out)

    return build
