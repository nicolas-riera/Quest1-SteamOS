#!/usr/bin/python3 -S
"""Remove old Steam shared memory segments once no process maps them or holds an fd."""
import os
import stat
import time


def clean(shm="/dev/shm", proc="/proc"):
    cutoff = time.time() - 60
    candidates = {}
    for name in os.listdir(shm):
        # /proc/PID/maps escapes newlines. Leave ambiguous names alone.
        if not name.startswith("u") or "\n" in name:
            continue
        uid, sep, _ = name[1:].partition("-Shm_")
        if not sep or not uid.isascii() or not uid.isdigit():
            continue
        path = os.path.join(shm, name)
        try:
            info = os.lstat(path)
        except FileNotFoundError:
            continue
        if stat.S_ISREG(info.st_mode) and info.st_mtime < cutoff:
            candidates[path] = info
    if not candidates:
        return 0

    # A mapping survives close(). Check maps first so the common all-mapped case needs no fd walk.
    def tasks():
        for pid in os.listdir(proc):
            if pid.isdigit():
                yield os.path.join(proc, pid)

    prefix = os.fsencode(os.path.join(shm, ""))
    for task in tasks():
        try:
            with open(task + "/maps", "rb") as maps:
                # Most of the 32,000 lines on the headset have no shared memory. Skip those
                # in blocks, finishing a line first so a split path is never lost.
                while block := maps.read(64 << 10):
                    if not block.endswith(b"\n"):
                        block += maps.readline()
                    if prefix not in block:
                        continue
                    for line in block.split(b"\n"):
                        pos = line.find(prefix)
                        if pos >= 0:
                            candidates.pop(os.fsdecode(line[pos:]), None)
        except (FileNotFoundError, ProcessLookupError):
            continue
        if not candidates:
            return 0

    for task in tasks():
        try:
            with os.scandir(task + "/fd") as fds:
                for fd in fds:
                    try:
                        candidates.pop(os.readlink(fd.path), None)
                    except FileNotFoundError:  # closed during the scan
                        continue
                    if not candidates:
                        return 0
        except (FileNotFoundError, ProcessLookupError):
            continue

    removed = 0
    for path, before in candidates.items():
        try:
            # A restarting client may have reused the name while we scanned /proc.
            now = os.lstat(path)
            if os.path.samestat(before, now) and now.st_ctime_ns == before.st_ctime_ns:
                os.unlink(path)
                removed += 1
        except FileNotFoundError:
            pass
    return removed


if __name__ == "__main__":
    count = clean()
    if count:
        print("q1-shmclean: removed %d orphaned segments" % count)
