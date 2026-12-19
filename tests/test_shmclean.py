"""q1-shmclean on a temporary tree. No files from the host's shared memory."""
import importlib.util
import mmap
import os
from pathlib import Path
import sys

import pytest

from conftest import ROOT

spec = importlib.util.spec_from_file_location("shmclean", Path(ROOT) / "device/q1-shmclean.py")
shmclean = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shmclean)


def old(shm, name):
    path = shm / ("u1000-Shm_" + name)
    path.write_bytes(bytes(4096))
    os.utime(path, (1, 1))
    return path


def test_no_old_segments_needs_no_proc(tmp_path):
    (tmp_path / "u1000-Shm_new").touch()
    (tmp_path / "u1000-Shm_directory").mkdir()
    other = old(tmp_path, "other").rename(tmp_path / "other")
    assert shmclean.clean(tmp_path, tmp_path / "no-proc") == 0
    assert other.exists()


@pytest.mark.skipif(sys.platform != "linux", reason="Linux process maps and fd symlinks")
def test_mapped_open_and_orphaned(tmp_path):
    shm = tmp_path / "shm"
    shm.mkdir()
    proc = tmp_path / "proc"
    proc.mkdir()
    (proc / "1").symlink_to("/proc/self")
    mapped = old(shm, "mapped file")
    opened = old(shm, "open")
    orphan = old(shm, "open part")  # splitting on whitespace used to unlink the open file above
    with mapped.open("rb") as f:
        region = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    with region, opened.open("rb"):
        assert shmclean.clean(shm, proc) == 1
        assert not orphan.exists() and opened.exists() and mapped.exists()
    assert shmclean.clean(shm, proc) == 2


def test_all_mapped_skips_fd_scan(tmp_path):
    live = old(tmp_path, "live")
    task = tmp_path / "proc/1"
    task.mkdir(parents=True)
    (task / "maps").write_bytes(b"1000-2000 rw-s 00000000 00:01 1 " + os.fsencode(live) + b"\n")
    (task / "fd").touch()  # not a directory, so scanning it would fail
    assert shmclean.clean(tmp_path, tmp_path / "proc") == 0
    assert live.exists()


def test_replaced_during_scan(tmp_path, monkeypatch):
    path = old(tmp_path, "reused")
    replacement = tmp_path / "replacement"
    replacement.touch()
    proc = tmp_path / "proc"
    proc.mkdir()
    listdir = os.listdir

    def restart(directory):
        if directory == proc and replacement.exists():
            replacement.replace(path)
        return listdir(directory)

    monkeypatch.setattr(os, "listdir", restart)
    assert shmclean.clean(tmp_path, proc) == 0
    assert path.exists()


def test_incomplete_scan_keeps_candidates(tmp_path, monkeypatch):
    path = old(tmp_path, "uncertain")
    task = tmp_path / "proc/1"
    task.mkdir(parents=True)
    (task / "maps").touch()

    def denied(directory):
        raise PermissionError(directory)

    monkeypatch.setattr(os, "scandir", denied)
    with pytest.raises(PermissionError):
        shmclean.clean(tmp_path, tmp_path / "proc")
    assert path.exists()


def test_split_mapping_path(tmp_path):
    live = old(tmp_path, "split")
    task = tmp_path / "proc/1"
    task.mkdir(parents=True)
    prefix = b"1000-2000 rw-s 00000000 00:01 1 "
    padding = (64 << 10) - len(prefix) - 4
    (task / "maps").write_bytes(b"x" * (padding - 1) + b"\n" + prefix + os.fsencode(live) + b"\n")
    assert shmclean.clean(tmp_path, tmp_path / "proc") == 0
    assert live.exists()
