#!/usr/bin/env python3
"""camrec.py FOLDER N: N frame sets of the four tracking cameras, for `passthrough_sim FOLDER 5` (src/camtap): each file is the four
640 x 480 pictures one after the other, by camera id. On the headset, as root, with tools/q1view/headset_side.py beside it.

They show the room: FOLDER must be in RAM (/dev/shm), nobody but root can read it, and it is deleted as soon as the numbers are
there. Never copy it off the headset."""
import os
import sys
import time


def record(folder, count, slots, pictures, seconds=15.0):
    """Writes up to `count` different frame sets; slots() -> [(capture, slot)] newest first, pictures(slot) as headset_side's"""
    if not os.path.realpath(folder).startswith("/dev/shm/"):
        raise ValueError("camera pictures stay in RAM: the folder must be in /dev/shm")
    os.makedirs(folder, mode=0o700, exist_ok=True)
    last, done, end = 0, 0, time.monotonic() + seconds
    while done < count and time.monotonic() < end:
        s = slots()
        p = pictures(s[0][1]) if s and s[0][0] != last else None
        if not p or p[1] != 15:  # (all four)
            time.sleep(0.003)
            continue
        last = s[0][0]
        with open(os.path.join(folder, "%03d.raw" % done), "wb") as f:
            f.write(b"".join(p[4]))
        done += 1
    return done


def main(argv):
    import mmap
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import headset_side as h
    with open(h.RING, "rb") as f:
        m = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
    done = record(argv[1], int(argv[2]), lambda: h.ring_slots(m), lambda slot: h.read_pictures(m, slot, 1))
    print(done, "frame sets")
    return 0 if done == int(argv[2]) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
