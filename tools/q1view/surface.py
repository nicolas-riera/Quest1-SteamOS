"""The headset's one surface for the four cameras, as q1-ptprovider makes it: a port of src/camtap/camera_surface.h
(HeadSurface) to numpy, step for step, in float32 like the original.

The driver's depth views give each camera its own depth; two cameras then put the same thing at two distances. The room
view does not draw those: it makes one soft surface around the head from all four (docs/passthrough.md, "One soft surface"
and "Seams, and one surface for the four cameras") and each camera's vertices take their distance where their ray meets
it. tests/test_q1view.py builds the C++ header and checks that this port gives the same vertices. A change to
camera_surface.h goes here too (that test fails until it does).
"""

import numpy as np

from geometry import COLS, ROWS, SCALE, VERTS

F = np.float32
SIZE = 96
CELL = F(0.034)


class Params:
    speck, reach = 1, 2
    edge, within, steepest = F(0.4), F(1.67), F(0.4)
    nearer, farther, calm, small, large, room = F(0.85), F(0.5), F(0.25), F(0.05), F(0.25), F(1 / 3.0)


def fast_atan2(y, x):
    """fast_atan2.h's polynomial, in float32"""
    y, x = np.asarray(y, F), np.asarray(x, F)
    ax, ay = np.abs(x), np.abs(y)
    mx, mn = np.maximum(ax, ay), np.minimum(ax, ay)
    z = mn / (mx + F(1e-30))
    z2 = z * z
    a = z * (F(0.9998660) + z2 * (F(-0.3302995) + z2 * (F(0.1801410) + z2 * (F(-0.0851330) + F(0.0208351) * z2))))
    b = F(1.57079633) - a
    c = np.where(ay > ax, b, a)
    e = np.where(x < 0, F(3.14159265) - c, c)
    return np.where(y < 0, -e, e).astype(F)


def cell_of(d):
    """directions from the head (n x 3) -> continuous cells (x right, y down)"""
    d = np.asarray(d, F)
    side = np.sqrt(d[:, 0] * d[:, 0] + d[:, 1] * d[:, 1])
    th = fast_atan2(side, -d[:, 2])
    k = np.where(side > F(1e-6), th / np.maximum(side, F(1e-30)) / CELL, F(0))
    h = F((SIZE - 1) * 0.5)
    return h + d[:, 0] * k, h - d[:, 1] * k


def sample(m, d):
    """a map's value in directions from the head, between its cells"""
    x, y = cell_of(d)
    x = np.clip(x, F(0), F(SIZE - 1.001))
    y = np.clip(y, F(0), F(SIZE - 1.001))
    ix, iy = x.astype(np.int32), y.astype(np.int32)
    fx, fy = x - ix, y - iy
    k = iy * SIZE + ix
    return ((m[k] * (1 - fx) + m[k + 1] * fx) * (1 - fy) + (m[k + SIZE] * (1 - fx) + m[k + SIZE + 1] * fx) * fy).astype(F)


def _box(v):
    """the sum over the 3 x 3 cells around each (nothing past the edge)"""
    g = np.pad(v.reshape(SIZE, SIZE), 1)
    w = g[:, :-2] + g[:, 1:-1] + g[:, 2:]
    return (w[:-2] + w[1:-1] + w[2:]).reshape(-1)


def _extreme(z, r, most):
    of = np.maximum if most else np.minimum
    g = z.reshape(SIZE, SIZE)
    for _ in range(r):
        p = np.pad(g, ((0, 0), (1, 1)), mode="edge")
        t = of(p[:, 1:-1], of(p[:, :-2], p[:, 2:]))
        p = np.pad(t, ((1, 1), (0, 0)), mode="edge")
        g = of(p[1:-1], of(p[:-2], p[2:]))
    return g.reshape(-1).astype(F)


def _mean(z, r):
    """the mean over 2 r + 1 cells each way; past the edge the last ones"""
    if r < 1:
        return z
    k = F(1.0 / (2 * r + 1))
    g = z.reshape(SIZE, SIZE)
    p = np.pad(g, ((0, 0), (r, r)), mode="edge")
    t = sum(p[:, j:j + SIZE] for j in range(2 * r + 1)) * k
    p = np.pad(t, ((r, r), (0, 0)), mode="edge")
    return (sum(p[j:j + SIZE] * k for j in range(2 * r + 1))).reshape(-1).astype(F)


def _sides(b):
    """per cell of a row, the nearer of its two neighbours (at the ends, itself)"""
    return np.maximum(np.concatenate((b[:1], b[:-1])), np.concatenate((b[1:], b[-1:])))


def _rejoin(z, most):
    """what is left after the opening grows back to `most` as far as it is joined to it: a sweep down, one up"""
    g, m = z.reshape(SIZE, SIZE).copy(), most.reshape(SIZE, SIZE)
    for k in range(2 * SIZE):
        y, b = (k, k - 1) if k < SIZE else (2 * SIZE - 1 - k, 2 * SIZE - k)
        if 0 <= b < SIZE:
            g[y] = np.maximum(g[y], np.minimum(m[y], np.maximum(g[b], _sides(g[b]))))
        if np.array_equal(g[y], m[y]):
            continue
        o, lim = g[y].tolist(), m[y].tolist()
        for x in range(1, SIZE):
            o[x] = max(o[x], min(lim[x], o[x - 1]))
        for x in range(SIZE - 2, -1, -1):
            o[x] = max(o[x], min(lim[x], o[x + 1]))
        g[y] = o
    return g.reshape(-1)


def _slope(z, d):
    """z raised to where it falls by at most d a cell from anything nearer: the same two sweeps"""
    g, down = z.reshape(SIZE, SIZE).copy(), np.arange(SIZE, dtype=F) * F(d)
    for k in range(2 * SIZE):
        y, b = (k, k - 1) if k < SIZE else (2 * SIZE - 1 - k, 2 * SIZE - k)
        if 0 <= b < SIZE:
            g[y] = np.maximum(g[y], np.maximum(g[b] - F(d), _sides(g[b]) - F(1.41421356) * F(d)))
        g[y] = np.maximum(g[y], np.maximum.accumulate(g[y] + down) - down)
        g[y] = np.maximum(g[y], (np.maximum.accumulate((g[y] + down[::-1])[::-1]) - down)[::-1])
    return g.reshape(-1)


def _fill_line(o, room=None):
    """what none sees along a line: the nearest seen value (half way between two seen ones each takes its side)"""
    last = -1
    n = len(o)
    for x in range(n):
        if o[x] > 0:
            for k in range(0 if last < 0 else (last + x + 1) // 2, x):
                o[k] = o[x]
            if last >= 0:
                for k in range(last + 1, (last + x + 1) // 2):
                    o[k] = o[last]
            last = x
    if last >= 0:
        for k in range(last + 1, n):
            o[k] = o[last]
    elif room is not None:
        for k in range(n):
            o[k] = room


class HeadSurface:
    def __init__(self):
        self.p = Params()
        self.first, self.settled = True, False
        self.had = [False] * 4
        self.last = [None] * 4
        self.kept = np.zeros(SIZE * SIZE, F)
        self.z = np.zeros(SIZE * SIZE, F)
        u = (np.arange(SIZE, dtype=F) - F((SIZE - 1) * 0.5)) * CELL
        uu, vv = np.meshgrid(u, -u)  # x right, y up (row 0 is the top)
        th = np.sqrt(uu * uu + vv * vv)
        s = np.where(th > F(1e-6), np.sin(th) / np.maximum(th, F(1e-30)), F(1))
        self.cell = np.stack([uu * s, vv * s, -np.cos(th)], -1).reshape(-1, 3).astype(F)

    def configure(self, dirs, pos):
        """dirs: four VERTS x 3 unit directions (head frame; 0 0 0: none); pos: the cameras' centres"""
        self.dir = np.array(dirs, F).reshape(4, VERTS, 3)
        self.dir[self.dir[:, :, 2] > F(-0.12)] = 0  # beyond 83 degrees no eye sees: the room's distance
        self.pos = np.array(pos, F).reshape(4, 3)
        self.has = np.any(self.dir != 0, axis=2)
        self.range = np.full((4, VERTS), F(3), F)
        self.out = np.full((4, VERTS), int(SCALE * self.p.room), np.uint16)
        self.first = True
        # Cast's vertices: every other one each way exactly; between them the mean of those around, where all four exist
        y, x = np.divmod(np.arange(VERTS), COLS)
        even = (x % 2 == 0) & (y % 2 == 0)
        self.exact_at = np.nonzero(even)[0]
        mid = np.nonzero(~even)[0]
        x0, y0 = x[mid] & ~1, y[mid] & ~1
        x1, y1 = np.minimum(COLS - 1, x0 + 2), np.minimum(ROWS - 1, y0 + 2)
        self.mid = mid
        self.k = np.stack([y0 * COLS + x0, y0 * COLS + x1, y1 * COLS + x0, y1 * COLS + x1], 1)
        self.fx = ((x[mid] - x0) * 0.5).astype(F)
        self.fy = ((y[mid] - y0) * 0.5).astype(F)

    def vertices(self, c):
        return self.out[c]

    def build(self, vertex, turn=None, frm=None):
        """vertex: four VERTS uint16 arrays (or None); turn: 3 x 3 row-major, this picture's head -> the last one's"""
        turn = None if turn is None else np.asarray(turn, F).reshape(3, 3)
        frm = None if frm is None else np.asarray(frm, F).reshape(3, 3)
        turned = turn is not None and not self.first and float(turn[0, 0] + turn[1, 1] + turn[2, 2]) < 3 - 1e-5
        same = not self.first
        for c in range(4):
            if not same:
                break
            same = (self.had[c] and np.array_equal(self.last[c], vertex[c])) if vertex[c] is not None else not self.had[c]
        if same and self.settled:
            if turned:
                self._turn(turn)
                for c in range(4):
                    self._cast(c)
            return
        if same:
            if turned:
                self._turn(turn)
            self._follow()
            return
        for c in range(4):
            self.had[c] = vertex[c] is not None
            if self.had[c]:
                self.last[c] = np.array(vertex[c], np.uint16)
        self._splat(vertex, frm)
        p = self.p
        base = self.z
        self.z = _rejoin(_extreme(_extreme(self.z, p.speck, False), p.speck, True), base)
        base = self.z
        self.z = _extreme(self.z, 1, True)
        w = np.clip((self.z / base - 1 - p.edge) / p.edge, F(0), F(1))
        self.z = (base + w * (self.z - base)).astype(F)
        if p.reach > 0:
            self.z = np.maximum(self.z, _extreme(np.where(self.z > p.within, self.z, F(0)).astype(F), p.reach, True))
        self.z = _mean(_slope(self.z, p.steepest), 1)
        if turned:
            self._turn(turn, False)
        self._follow()

    def _splat(self, vertex, m):
        z = np.zeros(SIZE * SIZE, F)
        t = None
        odd = None
        for k in range(4):
            c = k * 2 if k < 2 else (k - 2) * 2 + 1
            if k == 2:
                t = z.copy()
                near = _box((t > 0).astype(F)) > 0  # a bottom camera said something in or next to the cell
                y, x = np.divmod(np.arange(VERTS), COLS)
                odd = (x & 1).astype(bool) | (y & 1).astype(bool)
            if vertex[c] is None:
                continue
            v = np.asarray(vertex[c])
            use = (v != 0) & self.has[c]
            if k >= 2:
                use &= ~odd
            idx = np.nonzero(use)[0]
            r = (F(SCALE) / v[idx].astype(F))[:, None]
            q = self.pos[c] + self.dir[c][idx] * r
            p = q if m is None else (q @ m.T).astype(F)
            ln = np.sqrt((p * p).sum(1)).astype(F)
            x, y = cell_of(p)
            ix, iy = (x + F(0.5)).astype(np.int32), (y + F(0.5)).astype(np.int32)
            ok = (ix >= 0) & (iy >= 0) & (ix < SIZE) & (iy < SIZE)
            cell = iy * SIZE + ix
            if k >= 2:
                ok &= ~near[np.clip(cell, 0, SIZE * SIZE - 1)]
            np.maximum.at(z, cell[ok], (F(1) / ln[ok]).astype(F))
        for _ in range(2):  # the gaps between the cameras' vertices: the mean of what is around, twice
            n = (z > 0).astype(F)
            tz, un = _box(z), _box(n)
            z = np.where((z > 0) | (un < F(0.5)), z, tz / np.maximum(un, F(1e-30))).astype(F)
        g = z.reshape(SIZE, SIZE)  # what none of them sees: the nearest along the row, then along the column
        rows = [list(map(float, g[y])) for y in range(SIZE)]
        for o in rows:
            _fill_line(o)
        g = np.array(rows, F)
        cols = [list(map(float, g[:, x])) for x in range(SIZE)]
        for o in cols:
            _fill_line(o, float(self.p.room))
        self.z = np.array(cols, F).T.reshape(-1).copy()

    def _follow(self):
        d = self.z - self.kept
        if self.first:
            self.kept = self.kept + d
        else:
            p = self.p
            moved = np.clip((np.abs(d) / np.maximum(self.z, self.kept) - p.small) / (p.large - p.small), F(0), F(1))
            self.kept = (self.kept + d * (p.calm + (np.where(d > 0, p.nearer, p.farther) - p.calm) * moved)).astype(F)
        most = float(np.max(np.abs(d) / self.z))
        self.settled = self.first or most < 0.01
        self.first = False
        for c in range(4):
            self._cast(c)

    def _turn(self, m, depth_too=True):
        e = (self.cell @ m.T).astype(F)
        self.kept = sample(self.kept, e)
        if depth_too:
            self.z = sample(self.z, e)

    def _exact(self, c, idx):
        idx = idx[self.has[c][idx]]
        d = self.dir[c][idx]
        r = self.range[c][idx]
        active = np.ones(len(idx), bool)
        for _ in range(3):
            p = self.pos[c] + d * r[:, None]
            ln = np.sqrt((p * p).sum(1)).astype(F)
            to = (F(1) / np.maximum(sample(self.kept, p), F(1 / 30.0)) - ln).astype(F)
            rn = np.clip(r + to, F(0.1), F(30))
            r = np.where(active, rn, r).astype(F)
            active &= ~(np.abs(to) < F(0.02) * ln)
            if not active.any():
                break
        self.range[c][idx] = r
        self.out[c][idx] = np.minimum(F(65535), F(SCALE) / r + F(0.5)).astype(np.uint16)

    def _cast(self, c):
        self._exact(c, self.exact_at)
        all4 = self.has[c][self.k].all(1)
        self._exact(c, self.mid[~all4])
        o = self.out[c][self.k[all4]].astype(F)
        fx, fy = self.fx[all4], self.fy[all4]
        v = (o[:, 0] * (1 - fx) + o[:, 1] * fx) * (1 - fy) + (o[:, 2] * (1 - fx) + o[:, 3] * fx) * fy
        self.out[c][self.mid[all4]] = (v + F(0.5)).astype(np.uint16)
