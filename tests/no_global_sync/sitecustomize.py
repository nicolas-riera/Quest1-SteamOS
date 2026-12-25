"""Read by the Python programs that a test starts (conftest.py puts this folder in PYTHONPATH): os.sync() for the file systems of a
disk or an image that the program sees, one by one, in place of every one of the PC's (see conftest.py)."""
import ctypes
import os

DISKS = ("ext4", "btrfs", "xfs", "f2fs", "overlay")


def sync_disks():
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


if os.path.exists("/proc/self/mounts"):
    os.sync = sync_disks
