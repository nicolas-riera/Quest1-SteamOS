#!/usr/bin/python3
"""roomview-place.py: whether a picture of the room view that vrcompositor keeps stays with the room as the head turns, in pixels. No picture of the
room is made: q1-ptprovider draws blocks of gray (roomview-late.patch, PT_PATTERN=6), and nobody wears the headset.

  roomview-place.py motion FILE    a head for headplay.c, 40 s, in a loop: still, turned 7 degrees and back, tilted 7 and back, 3 cm aside and back, then
                                   turning 4.4 degrees each way 2.9 times a second (80 degrees a second)
  roomview-place.py check T0 [N]   as root, ./shift (shift.c) beside it, T0: when headplay said "playing" (CLOCK_MONOTONIC, s), N turns (8)

The blocks are fixed in the cameras' pictures, so in a new picture they are where they were in the view, however the head is turned. In a kept one
they must be where the room is: moved as far as the dashboard is, which vrcompositor draws in the room, in the same snapshot. The regions tell
themselves apart: those that a new picture leaves in place are blocks, those that moved with the turn are the dashboard. Needs the room view and the
dashboard on, "nobackdrop wholeeye drawpage nohud" in /tmp/quest1-layer (all of it in the eyes' buffers), the panels lit."""
import math
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

SPAN, YAW, TILT, ASIDE, TURNS = 40.0, 3.0, 9.0, 15.0, 22.0  # when each begins; the first three last 3 s
RAMP, ANGLE, FAR, SWING, HZ = 0.0875 * 2, 7.0, 0.03, 4.4, 2.9
HOLD, SNAP, HERE = "/tmp/q1-pt-hold", "/tmp/quest1-snap", os.path.dirname(os.path.abspath(sys.argv[0]))
W, H, R = 200, 120, 110
REGIONS = [(x, y) for x in (300, 620, 940) for y in (200, 380, 560, 740, 920, 1100, 1280)]


def step(t, at):
    """0 .. 1 .. 0, and its rate: smooth over RAMP, there for 3 s"""
    for begin, sign, base in ((at, 1, 0), (at + 3, -1, 1)):
        u = (t - begin) / RAMP
        if 0 <= u < 1:
            return base + sign * u * u * (3 - 2 * u), sign * 6 * u * (1 - u) / RAMP
    return (1.0 if at + RAMP <= t < at + 3 else 0.0), 0.0


def head(t):
    """yaw, pitch (rad), aside (m), and their rates"""
    a = math.radians(ANGLE)
    (y, dy), (p, dp), (x, dx) = step(t, YAW), step(t, TILT), step(t, ASIDE)
    y, dy = y * a, dy * a
    if TURNS <= t < SPAN - 1:
        n = 2 * math.pi * HZ
        ease, grows = min((1.0, 0), (t - TURNS, 1), (SPAN - 1 - t, -1))
        swing, s, c = math.radians(SWING), math.sin(n * (t - TURNS)), math.cos(n * (t - TURNS))
        y, dy = swing * ease * s, swing * (grows * s + ease * n * c)
    return y, p * a, x * FAR, dy, dp * a, dx * FAR


def motion(path):
    with open(path, "w", newline="\n") as f:
        for i in range(int(SPAN * 500) + 1):
            y, p, x, dy, dp, dx = head(i / 500 % SPAN)
            q = (math.sin(p / 2) * math.cos(y / 2), math.cos(p / 2) * math.sin(y / 2), -math.sin(p / 2) * math.sin(y / 2), math.cos(p / 2) * math.cos(y / 2))
            f.write("%d %.7f %.7f %.7f %.7f %.5f %.5f %.5f %.5f 0 0 %.5f 0 0\n" % ((i * 2000000,) + q + (dp, dy * math.cos(p), -dy * math.sin(p), x, dx)))


def user(*a):
    subprocess.run(["runuser", "-u", "steamos", "--"] + list(a), timeout=5)


def hold(on):
    if on:
        user("touch", HOLD)
    elif os.path.exists(HOLD):
        os.unlink(HOLD)


def snap(name):
    """a snapshot of the next frame: its name, or None"""
    out = "/tmp/q1-place-%s.ppm" % name
    user("touch", SNAP)
    for _ in range(300):
        if os.path.exists(SNAP + ".ppm"):
            os.rename(SNAP + ".ppm", out)
            return out
        time.sleep(0.005)
    return None


def moved(a, b):
    """{region: (dx, dy)} from picture a to b"""
    def one(at):
        return subprocess.run([HERE + "/shift", a, b] + [str(v) for v in at + (W, H, R)], capture_output=True, text=True).stdout
    with ThreadPoolExecutor(3) as pool:
        said = dict(zip(REGIONS, pool.map(one, REGIONS)))
    return {at: tuple(float(v) for v in o.split("shift dx ")[1].split(" (")[0].replace("dy", "").split()[:2]) for at, o in said.items() if "shift dx " in o}


def median(v):
    v = sorted(v)
    return v[len(v) // 2] if v else float("nan")


def columns(kept, blocks, world, axis):
    """(blocks' shift, dashboard's) side by side: in the same column for a turn, in the same row for a tilt, where both move alike"""
    pairs = []
    for b in blocks:
        same = [kept[w][axis] for w in world if w[axis] == b[axis] and w in kept]
        if same and b in kept:
            pairs.append((kept[b][axis], median(same)))
    return pairs


def check(t0, turns):
    def phase():
        return (time.monotonic() - t0) % SPAN

    def wait(until):
        time.sleep((until - phase()) % SPAN)
    blocks, world = [], []
    try:
        for name, at, axis in (("turned 7 degrees", YAW, 0), ("tilted 7 degrees", TILT, 1), ("3 cm aside", ASIDE, 0)):
            wait(at - 1)
            a = snap("a")
            wait(at - 0.3)
            hold(True)
            wait(at + 0.35)
            b = snap("b")
            hold(False)
            time.sleep(0.4)
            c = snap("c")
            if not (a and b and c):
                print("no snapshot: is vrcompositor drawing?")
                return 1
            kept, new = moved(a, b), moved(a, c)
            if at == YAW:  # what is what
                blocks = [r for r in new if max(map(abs, new[r])) <= 3 and abs(kept.get(r, (0, 0))[0]) > 20]
                world = [r for r in new if abs(new[r][0]) > 20]
                print("%d regions of blocks, %d of the dashboard" % (len(blocks), len(world)))
            pairs = columns(kept, blocks, world, axis)
            print("%s: a kept picture moved %.0f px in the view, the dashboard %.0f; a new picture %.0f (that is how far it goes when it comes)%s" % (
                name, median([kept[r][axis] for r in blocks if r in kept]), median([kept[r][axis] for r in world if r in kept]),
                median([new[r][axis] for r in blocks if r in new]), "; region by region, kept less dashboard: " + " ".join("%+.0f" % (p - q) for p, q in pairs) if pairs else ""))
        off = []
        for i in range(turns):
            if not TURNS + 1.5 < phase() < SPAN - 4:
                wait(TURNS + 1.5)
            time.sleep(i * 0.137 % 0.6)  # (anywhere in a swing)
            hold(True)
            time.sleep(0.26)
            # Two snapshots of one kept picture, against each other: against the still one (2026-12-25) the blocks were off by as far as the head had
            # turned when that picture was taken.
            a = snap("a")
            time.sleep(0.04)
            b = snap("b")
            hold(False)
            if a and b:
                kept = moved(a, b)
                pairs = columns(kept, blocks, world, 0)
                if pairs:
                    off += [p - q for p, q in pairs]
                    print("turning, from one frame of a kept picture to another: it moved %+.0f px, the dashboard %+.0f" % (median([p for p, _ in pairs]), median([q for _, q in pairs])))
        if off:
            print("turning: kept less dashboard, median %+.1f px, worst %.0f, of %d" % (median(off), max(map(abs, off)), len(off)))
    finally:
        hold(False)
        for n in "abc":
            if os.path.exists("/tmp/q1-place-%s.ppm" % n):
                os.unlink("/tmp/q1-place-%s.ppm" % n)
    return 0


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "motion":
        motion(sys.argv[2])
    elif len(sys.argv) > 2 and sys.argv[1] == "check":
        sys.exit(check(float(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) > 3 else 8))
    else:
        sys.exit(__doc__)
