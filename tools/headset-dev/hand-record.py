#!/usr/bin/env python3
"""Records and plays the hands q1handsd publishes (docs/hand-tracking.md, "The hand simulator"), on the headset.

A recording is somebody's motion: it stays on the headset, in a folder only root reads, and is deleted when its work is done.
Never in the repository, never copied out.

  hand-record.py record SECONDS OUT     q1handsd's memory at each new sample (hands mode, headset worn, with the wearer's go)
  hand-record.py flat REC FLAT          the samples as text, for hand-replay.cpp
  hand-record.py play REC [SECONDS]     back into q1handsd's memory, for the driver: q1handsd stopped first, the hands asked
                                        from the quick menu's request file; the recorded head goes with the hands
"""
import mmap
import os
import struct
import sys
import time

PATH, WAKE = "/run/q1track/hands", "/run/q1track/hands-wake"
SIZE = 4384  # struct q1hands_shm, version 3
HAND, STRIDE = 96, 416  # the hands' records


def samples(d):
    return tuple(struct.unpack_from("<q", d, HAND + STRIDE * h + 16)[0] for h in (0, 1))


def record(secs, out):
    f = os.open(PATH, os.O_RDONLY)
    m = mmap.mmap(f, SIZE, mmap.MAP_SHARED, mmap.PROT_READ)
    os.umask(0o077)
    last, n, end = None, 0, time.monotonic() + secs
    with open(out, "wb") as o:
        while time.monotonic() < end:
            seen, seq = time.monotonic_ns(), m[8:12]
            d = m[:]
            if not seq[0] & 1 and d[8:12] == m[8:12] == seq and samples(d) != last:
                last = samples(d)
                o.write(struct.pack("<q", seen) + d)
                n += 1
            time.sleep(0.002)
    print("%d updates with a new sample" % n)


def read(rec):
    with open(rec, "rb") as f:
        while True:
            b = f.read(8 + SIZE)
            if len(b) < 8 + SIZE:
                return
            yield struct.unpack_from("<q", b)[0], b[8:]


def flat(rec, out):
    os.umask(0o077)
    last = [0, 0]
    with open(out, "w", newline="\n") as o:
        for seen, d in read(rec):
            for h in (0, 1):
                at = HAND + STRIDE * h
                ts = samples(d)[h]
                if struct.unpack_from("<I", d, at + 8)[0] and ts != last[h]:
                    last[h] = ts
                    v = struct.unpack_from("<7f", d, at + 32) + struct.unpack_from("<76f", d, at + 64)
                    o.write("%d %d %d %s\n" % (h, ts, seen, " ".join("%.7g" % x for x in v)))


def play(rec, secs):
    fd = os.open(PATH, os.O_RDWR | os.O_CREAT, 0o644)
    os.ftruncate(fd, SIZE)
    m = mmap.mmap(fd, SIZE)
    try:
        w = os.open(WAKE, os.O_RDWR)
        wake = mmap.mmap(w, 64)
    except OSError:
        wake = None
    import ctypes
    libc = ctypes.CDLL(None)
    seq, first, start, n = 0, None, time.monotonic_ns(), 0
    for seen, d in read(rec):
        first = first or seen
        due = start + seen - first
        if due - start > secs * 1e9:
            break
        while time.monotonic_ns() < due:
            time.sleep(max(0, (due - time.monotonic_ns()) / 1e9))
        shift = time.monotonic_ns() - seen
        b = bytearray(d)
        struct.pack_into("<q", b, 16, struct.unpack_from("<q", d, 16)[0] + shift)
        for h in (0, 1):
            for at in (16, 24):
                struct.pack_into("<q", b, HAND + STRIDE * h + at,
                                 struct.unpack_from("<q", d, HAND + STRIDE * h + at)[0] + shift)
        struct.pack_into("<I", m, 8, seq + 1)
        m[0:8], m[12:SIZE] = bytes(b[0:8]), bytes(b[12:SIZE])
        seq += 2
        struct.pack_into("<I", m, 8, seq)
        if wake:
            c = ctypes.c_uint32.from_buffer(wake, 4)
            c.value += 1
            libc.syscall(98, ctypes.byref(c), 1, 0x7FFFFFFF, None, None, 0)  # futex wake (arm64)
            del c
        n += 1
    os.unlink(PATH)
    print("%d updates played in %.1f s" % (n, (time.monotonic_ns() - start) / 1e9))


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 3 and a[0] == "record":
        record(float(a[1]), a[2])
    elif len(a) == 3 and a[0] == "flat":
        flat(a[1], a[2])
    elif len(a) in (2, 3) and a[0] == "play":
        play(a[1], float(a[2]) if len(a) == 3 else 1e9)
    else:
        sys.exit(__doc__)
