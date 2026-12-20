"""A made-up headset for q1view --fake and the tests: four cameras placed roughly as the Quest 1's, in a room with a
table and a moving ball, giving the same depth views the driver publishes (no headset, no real camera picture)."""

import math

from geometry import COLS, SCALE, VERTS, camera_rays

ROOM = ((-2.0, 0.0, -3.0), (2.0, 2.6, 2.5))
TABLE = ((-1.1, 0.0, -1.5), (-0.5, 0.75, -0.9))


def _rot(yaw, pitch):
    """Head from OpenCV camera axes: turned by pitch (about x), then yaw (about y)."""
    cy, sy, cp, sp = math.cos(yaw), math.sin(yaw), math.cos(pitch), math.sin(pitch)
    ry = ((cy, 0, sy), (0, 1, 0), (-sy, 0, cy))
    rx = ((1, 0, 0), (0, cp, -sp), (0, sp, cp))
    r0 = ((1, 0, 0), (0, -1, 0), (0, 0, -1))
    mul = lambda a, b: tuple(tuple(sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)) for i in range(3))
    return mul(mul(ry, rx), r0)


def calibration():
    """The four cameras in camera_calibration_v2.json's terms (id 0/2 bottom left/right, 1/3 top left/right)."""
    place = {0: (0.55, -0.5, (-0.07, -0.03, -0.05)), 2: (-0.55, -0.5, (0.07, -0.03, -0.05)),
             1: (0.75, 0.35, (-0.08, 0.03, -0.04)), 3: (-0.75, 0.35, (0.08, 0.03, -0.04))}
    cams = []
    for cid in range(4):
        yaw, pitch, t = place[cid]
        r = _rot(yaw, pitch)
        m = [r[0][0], r[0][1], r[0][2], t[0], r[1][0], r[1][1], r[1][2], t[1], r[2][0], r[2][1], r[2][2], t[2], 0, 0, 0, 1]
        cams.append({"id": cid, "f": 191.0, "cx": 319.5, "cy": 239.5, "k": [0.29, 0.0, -0.15, 0.09, -0.02, 0.0],
                     "p": [0.0, 0.0], "m": m, "w": 640, "h": 480})
    return {"cams": cams}


def head_pose(t):
    yaw = 0.6 * math.sin(0.25 * t)
    c, s = math.cos(yaw), math.sin(yaw)
    return (c, 0.0, s, 0.3 * math.sin(0.3 * t), 0.0, 1.0, 0.0, 1.6, -s, 0.0, c, 0.5)


def ball(t):
    return (0.3 + 0.4 * math.sin(0.7 * t), 1.2, -1.2), 0.25


def _box_in(o, d, lo, hi):
    """Distance at which a ray from inside the box leaves it."""
    best = 1e9
    for k in range(3):
        if d[k] > 1e-9:
            best = min(best, (hi[k] - o[k]) / d[k])
        elif d[k] < -1e-9:
            best = min(best, (lo[k] - o[k]) / d[k])
    return best


def _box_out(o, d, lo, hi):
    """Distance at which a ray from outside hits the box, or None."""
    t0, t1 = 0.0, 1e9
    for k in range(3):
        if abs(d[k]) < 1e-9:
            if not lo[k] <= o[k] <= hi[k]:
                return None
            continue
        a, b = (lo[k] - o[k]) / d[k], (hi[k] - o[k]) / d[k]
        t0, t1 = max(t0, min(a, b)), min(t1, max(a, b))
    return t0 if t0 <= t1 and t0 > 0 else None


def _sphere(o, d, c, r):
    oc = (o[0] - c[0], o[1] - c[1], o[2] - c[2])
    b = oc[0] * d[0] + oc[1] * d[1] + oc[2] * d[2]
    q = b * b - (oc[0] ** 2 + oc[1] ** 2 + oc[2] ** 2 - r * r)
    if q < 0:
        return None
    t = -b - math.sqrt(q)
    return t if t > 0 else None


def cast(o, d, t):
    """(distance, gray) of the first thing the ray meets."""
    hits = [(_box_in(o, d, *ROOM), 0)]
    for h, what in ((_box_out(o, d, *TABLE), 1), (_sphere(o, d, *ball(t)), 2)):
        if h is not None:
            hits.append((h, what))
    r, what = min(hits)
    p = (o[0] + d[0] * r, o[1] + d[1] * r, o[2] + d[2] * r)
    checker = (math.floor(p[0] * 4) + math.floor(p[1] * 4) + math.floor(p[2] * 4)) & 1
    gray = (200, 150, 230)[what] - 70 * checker
    return r, gray


class FakeHeadset:
    """Frame sets as headset_side.py sends them, with pictures at one pixel in 8 (a vertex's gray each)."""

    def __init__(self):
        self.cal = calibration()
        self.rays = [camera_rays(c) for c in sorted(self.cal["cams"], key=lambda c: c["id"])]

    def frame(self, t):
        pose = head_pose(t)
        m = pose
        depth = [0] * (4 * VERTS)
        pictures = []
        for c, (pos, rays) in enumerate(self.rays):
            o = (m[0] * pos[0] + m[1] * pos[1] + m[2] * pos[2] + m[3], m[4] * pos[0] + m[5] * pos[1] + m[6] * pos[2] + m[7],
                 m[8] * pos[0] + m[9] * pos[1] + m[10] * pos[2] + m[11])
            grays = bytearray(VERTS)
            for i, d in enumerate(rays):
                if d is None:
                    continue
                wd = (m[0] * d[0] + m[1] * d[1] + m[2] * d[2], m[4] * d[0] + m[5] * d[1] + m[6] * d[2],
                      m[8] * d[0] + m[9] * d[1] + m[10] * d[2])
                r, g = cast(o, wd, t)
                depth[c * VERTS + i] = min(65535, int(SCALE / max(r, 0.13) + 0.5))
                grays[i] = g
            pictures.append(b"".join(bytes(grays[y * COLS:y * COLS + COLS - 1]) for y in range(60)))
        return pose, depth, pictures, 80, 60
