#!/usr/bin/python3
"""headrec.py: heads for pred-log-vrlink.patch to replay to the PC, and a check of the rates they come with. No packages needed.
  headrec.py record SECONDS FILE   as root on the headset: q1trackd's head, each new pose. The wearer's: keep it local, delete it after
  headrec.py turns FILE [SECONDS]  a made-up head: turns and nods about the neck, 60 s (nobody wears the headset, nothing private)
  headrec.py check FILE            the linear velocity against the position it is the velocity of: how late it comes, its size, and
                                   whether it is that of another point of the head (metres from the pose's, right, up, back)
A line: t_ns, orientation x y z w, angular rate (the head's frame, rad/s), position (m), linear velocity (m/s)."""
import math
import mmap
import random
import struct
import sys
import time

NECK = (0.0, 0.075, -0.0805)  # to between the eyes (src/v4l2shim/quest1_head_line.h)


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def rot(q, v):
    """v turned by q (x y z w)"""
    c = cross(q[:3], v)
    d = cross(q[:3], c)
    return tuple(v[i] + 2 * (q[3] * c[i] + d[i]) for i in range(3))


def line(t, q, w, p, v):
    return "%d %s\n" % (t, " ".join("%.7f" % x for x in (*q, *w, *p, *v)))


def read(path):
    rows = []
    with open(path, encoding="ascii") as f:
        for text in f:
            x = [float(n) for n in text.split()]
            if len(x) == 14:
                rows.append((x[0] * 1e-9, tuple(x[1:5]), tuple(x[5:8]), tuple(x[8:11]), tuple(x[11:14])))
    return rows


def record(secs, path):
    # struct q1track_shm (src/q1track/q1track_shm.h): seq at 8, updates at 24, the head's pose from 40
    with open("/run/q1track/poses", "rb") as f, open(path, "w", encoding="ascii") as out:
        m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        last, n, end = None, 0, time.monotonic() + secs
        while time.monotonic() < end:
            seq = struct.unpack_from("<I", m, 8)[0]
            b = m[24:116]
            if not seq & 1 and struct.unpack_from("<I", m, 8)[0] == seq:
                updates = struct.unpack_from("<Q", b)[0]
                valid, _, _, t = struct.unpack_from("<IIqq", b, 16)
                x = struct.unpack_from("<13f", b, 40)
                if updates != last and valid:
                    last, n = updates, n + 1
                    out.write(line(t, x[:4], x[7:10], x[4:7], x[10:13]))
            time.sleep(0.0005)
    print("%d poses" % n)


def turns(path, secs, seed=1):
    """Turns of up to 55 degrees aside at 50 to 400 degrees a second (peak), nods of up to 15, rests between them."""
    rnd = random.Random(seed)

    def moves(most, slow, fast):
        out, t, at = [], 0.5, 0.0
        while t < secs:
            to = rnd.uniform(-most, most)
            took = max(0.18, 1.875 * abs(to - at) / rnd.uniform(slow, fast))
            out.append((t, took, math.radians(at), math.radians(to)))
            t, at = t + took + rnd.uniform(0.1, 0.8), to
        return out

    yaws, nods = moves(55, 50, 400), moves(15, 20, 100)

    def angle(ms, t):
        a = 0.0
        for start, took, was, to in ms:
            if t < start:
                break
            s = min(1.0, (t - start) / took)
            a = was + (to - was) * s * s * s * (10 - 15 * s + 6 * s * s)
        return a

    def pose(t):
        y, x = angle(yaws, t) / 2, angle(nods, t) / 2
        q = (math.cos(y) * math.sin(x), math.sin(y) * math.cos(x), -math.sin(y) * math.sin(x), math.cos(y) * math.cos(x))
        e = rot(q, NECK)
        return q, (e[0] + 0.01 * math.sin(1.6 * t), e[1], e[2] + 0.008 * math.sin(2.3 * t))

    with open(path, "w", encoding="ascii") as f:
        for i in range(int(secs * 500)):
            t, h = i / 500, 1e-3
            q, p = pose(t)
            (a, pa), (b, pb) = pose(t - h), pose(t + h)
            # the rate in the head's frame: 2 q^-1 dq/dt
            d = [(b[k] - a[k]) / (2 * h) for k in range(4)]
            c = cross(q[:3], d[:3])
            w = tuple(2 * (q[3] * d[k] - d[3] * q[k] - c[k]) for k in range(3))
            f.write(line(1000000000 + i * 2000000, q, w, p, tuple((pb[k] - pa[k]) / (2 * h) for k in range(3))))


def solve(a, b):
    n = len(b)
    m = [list(a[i]) + [b[i]] for i in range(n)]
    for i in range(n):
        p = max(range(i, n), key=lambda r: abs(m[r][i]))
        m[i], m[p] = m[p], m[i]
        if abs(m[i][i]) < 1e-12:
            return None
        for r in range(n):
            if r != i:
                k = m[r][i] / m[i][i]
                m[r] = [x - k * y for x, y in zip(m[r], m[i])]
    return [m[i][n] / m[i][i] for i in range(n)]


def check(rows):
    """(ms the velocity comes late, its size against the position's, the point it is of: metres right, up, back, what is left cm/s)"""
    best = None
    ts = [r[0] for r in rows]
    for late in range(-20, 41, 2):  # ms
        aa, ab, bb, n = [[0.0] * 4 for _ in range(4)], [0.0] * 4, 0.0, 0
        j = 0
        for i in range(25, len(rows) - 25):
            lo, hi = rows[i - 4], rows[i + 4]
            span = hi[0] - lo[0]
            if not 0.008 < span < 0.04:
                continue
            want = ts[i] + late * 1e-3
            j = max(0, min(j, len(rows) - 1))
            while j + 1 < len(rows) and ts[j + 1] <= want:
                j += 1
            while j > 0 and ts[j] > want:
                j -= 1
            v = rows[j][4]
            dp = [(hi[3][k] - lo[3][k]) / span for k in range(3)]
            # dp = size v - w x point: the given velocity is dp + w x point when it is that of the point
            arms = [rot(rows[i][1], cross(rows[i][2], e)) for e in ((1, 0, 0), (0, 1, 0), (0, 0, 1))]
            for k in range(3):
                x = (v[k], -arms[0][k], -arms[1][k], -arms[2][k])
                for r in range(4):
                    ab[r] += x[r] * dp[k]
                    for c in range(4):
                        aa[r][c] += x[r] * x[c]
                bb += dp[k] ** 2
                n += 1
        s = solve(aa, ab) if n else None
        if s is None:
            continue
        left = math.sqrt(max(0.0, bb - sum(s[r] * ab[r] for r in range(4))) / n * 3) * 100
        if best is None or left < best[-1]:
            best = (late, 1 / s[0] if s[0] else 0.0, s[1] / s[0], s[2] / s[0], s[3] / s[0], left)
    return best


def main():
    a = sys.argv[1:]
    if len(a) == 3 and a[0] == "record":
        record(float(a[1]), a[2])
    elif len(a) in (2, 3) and a[0] == "turns":
        turns(a[1], float(a[2]) if len(a) == 3 else 60)
    elif len(a) == 2 and a[0] == "check":
        got = check(read(a[1]))
        if got is None:
            sys.exit("too few poses, or a head that did not turn")
        print("the velocity comes %d ms late, %.2f of the position's own, of the point %.3f %.3f %.3f m from the pose's "
              "(right, up, back); %.1f cm/s left" % got)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
