"""q1view's geometry: the passthrough's depth views turned into points of the room, as the headset itself does.

The rays are q1-ptprovider's (src/camtap/ptprovider.cpp PixelRay: the driver's FisheyeRay of camera_views.h over
Project62, at the raw pixel minus half a pixel, turned by DeviceFromCamera), one per depth vertex: every 8th raw pixel of
each camera, 81 x 61 (quest1_camera_ring.h Q1CAM_VIEW_*). A vertex holds the inverse distance from its camera in
1 / 8191.875 per metre; the point is the camera's position plus the ray times that distance, in the head frame (OpenVR
axes: x right, y up, -z ahead), then in SteamVR's raw tracking space by the frame set's capture pose.
"""

import math

STEP, W, H = 8, 640, 480
COLS, ROWS = W // STEP + 1, H // STEP + 1
VERTS = COLS * ROWS
SCALE = 8191.875
FIXED_M = 2.0  # where the pictures are put when there is no depth (the room view's own sphere is 3 m)


def project62(c, d):
    """Fisheye62 projection of a raw camera direction (OpenCV axes) to a raw pixel, or None (Project62)."""
    r = math.hypot(d[0], d[1])
    th = math.atan2(r, d[2])
    if th > 1.6:
        return None
    t2, poly, tp = th * th, 1.0, 1.0
    for k in c["k"]:
        tp *= t2
        poly += k * tp
    thd = th * poly
    u = thd * d[0] / r if r > 1e-12 else 0.0
    v = thd * d[1] / r if r > 1e-12 else 0.0
    r2, (p0, p1) = u * u + v * v, c["p"]
    ut = u + 2 * p0 * u * v + p1 * (r2 + 2 * u * u)
    vt = v + 2 * p1 * u * v + p0 * (r2 + 2 * v * v)
    return c["f"] * ut + c["cx"], c["f"] * vt + c["cy"]


def _dir(a, b):
    th = math.hypot(a, b)
    s = math.sin(th) / th if th > 1e-9 else 1.0
    return (a * s, b * s, math.cos(th))


def fisheye_ray(c, px, py):
    """The raw camera direction that projects to (px, py), or None where the model folds back (FisheyeRay)."""
    f = c["f"]
    u, v = (px - c["cx"]) / f, (py - c["cy"]) / f
    for _ in range(25):
        th = math.hypot(u, v)
        if th > 1.5:
            u, v = u * 1.5 / th, v * 1.5 / th
        a, b, cc = _dir(u, v), _dir(u + 1e-5, v), _dir(u, v + 1e-5)
        pa, pb, pc = project62(c, a), project62(c, b), project62(c, cc)
        if pa is None or pb is None or pc is None:
            return None
        x, y = pa
        j0, j1, j2, j3 = (pb[0] - x) / 1e-5, (pc[0] - x) / 1e-5, (pb[1] - y) / 1e-5, (pc[1] - y) / 1e-5
        det = j0 * j3 - j1 * j2
        if det < 0.02 * f * f:
            return None
        ex, ey = px - x, py - y
        if abs(ex) + abs(ey) < 1e-4:
            return a
        u += (j3 * ex - j1 * ey) / det
        v += (-j2 * ex + j0 * ey) / det
    return None


def camera_rays(c):
    """(position, [head-frame ray or None] * VERTS) of one camera."""
    m = c["m"]
    rays = []
    for i in range(VERTS):
        r = fisheye_ray(c, (i % COLS) * STEP - 0.5, (i // COLS) * STEP - 0.5)
        rays.append(None if r is None else (m[0] * r[0] + m[1] * r[1] + m[2] * r[2],
                                            m[4] * r[0] + m[5] * r[1] + m[6] * r[2],
                                            m[8] * r[0] + m[9] * r[1] + m[10] * r[2]))
    return (m[3], m[7], m[11]), rays


def corner_rays(rays):
    """The rays of a camera's four picture corners (for its frustum), each the first vertex with a ray along the diagonal
    from that corner: the model folds back at some corners."""
    out = []
    for x0, y0 in ((0, 0), (COLS - 1, 0), (0, ROWS - 1), (COLS - 1, ROWS - 1)):
        sx, sy = (1 if x0 == 0 else -1), (1 if y0 == 0 else -1)
        d = None
        for s in range(ROWS // 2):
            d = rays[(y0 + sy * s) * COLS + x0 + sx * s]
            if d is not None:
                break
        out.append(list(d) if d is not None else [0.0, 0.0, -1.0])
    return out


def frame_points(cams, depth, pose, have_depth):
    """cams: [(position, rays)] by camera id; depth: 4 * VERTS inverse distances (0: none); pose: raw_from_head, 3 x 4.

    Returns (points, distances): 4 * VERTS * 3 floats in raw tracking space, and each vertex's distance from its camera
    (0: no point). Without depth every ray ends at FIXED_M, so that the pictures still show."""
    pts = [0.0] * (4 * VERTS * 3)
    dist = [0.0] * (4 * VERTS)
    m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11 = pose
    for c, (pos, rays) in enumerate(cams):
        px, py, pz = pos
        base = c * VERTS
        for i, d in enumerate(rays):
            if d is None:
                continue
            if have_depth:
                inv = depth[base + i]
                if not inv:
                    continue
                r = SCALE / inv
            else:
                r = FIXED_M
            x, y, z = px + d[0] * r, py + d[1] * r, pz + d[2] * r
            k = (base + i) * 3
            pts[k] = m0 * x + m1 * y + m2 * z + m3
            pts[k + 1] = m4 * x + m5 * y + m6 * z + m7
            pts[k + 2] = m8 * x + m9 * y + m10 * z + m11
            dist[base + i] = r
    return pts, dist


def triangles(dist, edge=1.3):
    """The mesh's triangles, a list per camera (vertex numbers over the four cameras): a cell of four vertices that all
    have a point, cut where its distances differ by more than edge times (a depth edge: the near and the far side are not
    one surface; None: never, as the headset's soft surface is drawn)."""
    out = []
    for c in range(4):
        idx = []
        out.append(idx)
        base = c * VERTS
        for y in range(ROWS - 1):
            row = base + y * COLS
            for x in range(COLS - 1):
                a = row + x
                b = a + COLS
                d0, d1, d2, d3 = dist[a], dist[a + 1], dist[b], dist[b + 1]
                lo = min(d0, d1, d2, d3)
                if lo <= 0 or edge is not None and max(d0, d1, d2, d3) > edge * lo:
                    continue
                idx += (a, a + 1, b, a + 1, b + 1, b)
    return out


def vertex_grays(pictures, w, h):
    """The gray of each vertex in its camera's picture (pictures: four w x h byte strings, empty: 128)."""
    sx, sy = w / W, h / H
    out = bytearray(4 * VERTS)
    for c, pic in enumerate(pictures):
        if len(pic) != w * h:
            out[c * VERTS:(c + 1) * VERTS] = b"\x80" * VERTS
            continue
        for i in range(VERTS):
            x = min(w - 1, int((i % COLS) * STEP * sx))
            y = min(h - 1, int((i // COLS) * STEP * sy))
            out[c * VERTS + i] = pic[y * w + x]
    return out


class VoxelMap:
    """The room built from the frame sets: one gray per cell of `size` metres, kept once seen `keep` times (a lone wrong
    depth is not kept). Only points nearer than max_range: the stereo's depth is coarse beyond."""

    BIAS = 1 << 20

    def __init__(self, size=0.04, cap=400000, max_range=4.0, keep=2):
        self.size, self.cap, self.max_range, self.keep = size, cap, max_range, keep
        self.cells = {}
        self.version = 0
        self.full = False

    def clear(self):
        self.cells.clear()
        self.full = False
        self.version += 1

    def add(self, pts, dist, grays):
        s, b, cells = 1.0 / self.size, self.BIAS, self.cells
        for i, r in enumerate(dist):
            if r <= 0 or r > self.max_range:
                continue
            k = i * 3
            key = (int(math.floor(pts[k] * s)) + b) << 42 | (int(math.floor(pts[k + 1] * s)) + b) << 21 | \
                (int(math.floor(pts[k + 2] * s)) + b)
            g = grays[i]
            old = cells.get(key)
            if old is None:
                if len(cells) >= self.cap:
                    self.full = True
                    continue
                cells[key] = g << 8 | 1
            else:
                n = old & 255
                cells[key] = ((old >> 8) * n + g) // (n + 1) << 8 | min(255, n + 1)
        self.version += 1

    def points(self):
        """(centres: n * 3 floats, grays: n bytes) of the cells kept."""
        s, b, m = self.size, self.BIAS, (1 << 21) - 1
        xyz, grays = [], bytearray()
        for key, v in self.cells.items():
            if (v & 255) < self.keep:
                continue
            xyz += (((key >> 42) - b + 0.5) * s, (((key >> 21) & m) - b + 0.5) * s, ((key & m) - b + 0.5) * s)
            grays.append(v >> 8)
        return xyz, bytes(grays)
