"""Shared helpers for the unit tests (python3 -m pytest, from the repository root).

The tests run on any PC (Linux, macOS, Windows), without the headset: Python code is imported from its folder, native code (C, C++)
is built from Python with the host's compiler and run there. A test that needs a tool the PC lacks (gcc, g++) is
skipped, not failed. Nothing here touches a headset, adb or fastboot.
"""
import os
import shutil
import subprocess
import sys
import time

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "installer"))


NO_GLOBAL_SYNC = os.path.join(ROOT, "tests", "no_global_sync")


@pytest.fixture(autouse=True)
def no_global_sync(monkeypatch):
    """The installer ends its steps with os.sync(), which waits for every file system of the PC, those of others too: one FUSE
    mount without an answer, and the run stood still for good (2026-12-25, in WSL: a dozen of them, unkillable). Here and in the
    Python programs that a test starts ("build" is one), it is the disks' own."""
    if sys.platform == "linux":
        code = os.path.join(NO_GLOBAL_SYNC, "sitecustomize.py")
        real = os.sync
        with open(code, encoding="utf-8") as f:
            exec(compile(f.read(), code, "exec"), {"__name__": "sitecustomize"})
        ours, os.sync = os.sync, real
        monkeypatch.setattr(os, "sync", ours)
        monkeypatch.setenv("PYTHONPATH", os.pathsep.join(filter(None, [NO_GLOBAL_SYNC, os.environ.get("PYTHONPATH")])))


@pytest.fixture
def root():
    return ROOT


def unmount(at):
    """umount, tried again while the target is busy: it is for an instant, now and then, with ten parts of the suite at work (2026-12-28).
    Then waited for until the file system is really gone: another test's mount namespace, made in between, keeps a copy of each mount for as
    long as it lives, and nobody can mount the disk read only while that one can write (2026-12-29)."""
    with open("/proc/self/mountinfo") as f:
        disk = next((l.split(" - ")[1].split()[1] for l in f if l.split()[4] == os.path.realpath(str(at))), "")
    for _ in range(50):
        r = subprocess.run(["umount", str(at)], capture_output=True, text=True)
        if r.returncode == 0 or "busy" not in r.stderr:
            break
        time.sleep(0.2)
    assert r.returncode == 0, r.stderr
    for _ in range(150):
        if not disk or not os.path.exists("/sys/fs/ext4/" + os.path.basename(disk)):
            break
        time.sleep(0.2)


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
