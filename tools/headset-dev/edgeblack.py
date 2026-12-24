#!/usr/bin/python3
"""edgeblack.py N: as root during a Steam Link VR stream, how much of each eye a head turn leaves black at the picture's side.
Monado's output (QUEST1_WARP_USAGE=0, fake-motion-monado.patch applied): a still reference, then N snapshots under a yaw
($MOTION, "DEG HZ", 45 1.5 by default: 424 degrees a second at most); per snapshot, for the left and the right eye, the percentage
of the pixels that are black and were not in the reference. A bright world on the PC, nothing over it. The snapshots are deleted."""
import os
import subprocess
import sys
import time

SNAP = "/tmp/quest1-snap-monado"
STEP = 8  # one pixel in 8, both ways


def black(ppm):
    """(left eye, right eye): for each pixel looked at, whether it is black. The left half of the output is the right eye."""
    kind, w, h, _ = ppm[:32].split(None, 4)[:4]
    assert kind == b"P6"
    w, h = int(w), int(h)
    at = len(ppm) - w * h * 3
    eyes = ([], [])
    for y in range(0, h, STEP):
        row = at + y * w * 3
        for x in range(0, w, STEP):
            p = row + x * 3
            eyes[x < w // 2].append(max(ppm[p:p + 3]) <= 1)
    return eyes


def new_black(ref, cur):
    return [100.0 * sum(c and not r for r, c in zip(a, b)) / len(a) for a, b in zip(ref, cur)]


def snap():
    for p in (SNAP + ".ppm", SNAP):
        if os.path.exists(p):
            os.unlink(p)
    open(SNAP, "w").close()
    end = time.monotonic() + 5
    while not os.path.exists(SNAP + ".ppm"):
        if time.monotonic() > end:
            sys.exit("no snapshot: is Monado's output linear (QUEST1_WARP_USAGE=0)?")
        time.sleep(0.01)
    with open(SNAP + ".ppm", "rb") as f:
        data = f.read()
    os.unlink(SNAP + ".ppm")
    return data


def fake(motion):
    subprocess.run(["runuser", "-u", "steamos", "--", "sh", "-c", "echo %s > /tmp/q1-fake-yaw" % motion])


def main():
    got = []
    try:
        fake("0 0")
        time.sleep(1.5)
        ref = black(snap())
        fake(os.environ.get("MOTION", "45 1.5"))
        time.sleep(1.5)
        for _ in range(int(sys.argv[1])):
            got.append(new_black(ref, black(snap())))
            print("%5.1f %5.1f" % tuple(got[-1]), flush=True)
    finally:
        fake("0 0")
    for name, k in (("left", 0), ("right", 1)):
        x = sorted(g[k] for g in got)
        print("%s eye: mean %.1f %%, most %.1f" % (name, sum(x) / len(x), x[-1]))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main()
