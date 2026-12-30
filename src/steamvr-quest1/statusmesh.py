"""The part "status" of our controllers' render models: where SteamVR's dashboard draws a controller's battery and side.

The dashboard draws both on that part of the model (systemui.js, SteamVR 2.19.3: a 256 x 256 panel whose
rendermodel_component_name is "status"). Valve's Frame, Index and Vive controllers have it; the Oculus and Windows Mixed
Reality models have none, and SteamVR then left the icons in the air at the corner of its panels (2026-12-26, #203).
Ours is a square on the top of the handle, laid on the body's own mesh, the picture's top towards the controller's front,
with its own material and 256 x 256 transparent picture, as Valve's Index and Vive models (#204: a first patch with the
body's material showed SteamVR's whole page; whether these two files cure that is to be seen worn).
Used by mkrendermodel.py and mkwmrmodel.py."""
import struct
import zlib

SIZE = 0.02  # metres: the handles' top is 24 mm wide or more
LIFT = 0.0008  # above the body: its creases poke up to 0.7 mm through the square's flat pieces
STEPS = 8
PICTURE = 256


def _triangles(path):
    """The OBJ's triangles."""
    v, out = [], []
    with open(path, encoding="latin-1") as f:
        for line in f:
            a = line.split()
            if a[:1] == ["v"]:
                v.append(tuple(map(float, a[1:4])))
            elif a[:1] == ["f"]:
                i = [int(c.split("/")[0]) - 1 for c in a[1:]]
                out += [(v[i[0]], v[i[k]], v[i[k + 1]]) for k in range(1, len(i) - 1)]
    return out


def _top(triangles, x, z):
    """The highest y of the body at (x, z), or None."""
    best = None
    for a, b, c in triangles:
        d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
        if abs(d) < 1e-12:
            continue
        u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d
        w = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d
        if u < -1e-9 or w < -1e-9 or u + w > 1 + 1e-9:
            continue
        y = u * a[1] + w * b[1] + (1 - u - w) * c[1]
        if best is None or y > best:
            best = y
    return best


def place(triangles, z):
    """The square's points, rows from the front (smaller z) to the back, each from -x to +x."""
    near = [t for t in triangles if min(p[2] for p in t) <= z + SIZE and max(p[2] for p in t) >= z - SIZE]
    # the middle of the handle's top: of what is less than 3 mm under its highest point at z
    xs = [p[0] for t in near for p in t]
    ys = []
    if xs:
        x = min(xs)
        while x <= max(xs):
            y = _top(near, x, z)
            if y is not None:
                ys.append((x, y))
            x += 0.001
    if not ys:
        raise ValueError("no body at z %.3f" % z)
    top = max(y for _, y in ys)
    ridge = [x for x, y in ys if y > top - 0.003]
    cx = (min(ridge) + max(ridge)) / 2
    rows = []
    for j in range(STEPS + 1):
        pz = z + SIZE * (j / STEPS - 0.5)
        row = []
        for i in range(STEPS + 1):
            px = cx + SIZE * (i / STEPS - 0.5)
            y = _top(near, px, pz)
            if y is None or y < top - 0.012:
                raise ValueError("the body is not under the whole square at z %.3f" % z)
            row.append((px, y + LIFT, pz))
        rows.append(row)
    return rows


def _picture(path):
    """A transparent PICTURE x PICTURE PNG, in whose place SteamVR draws its panel."""
    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xffffffff)
    raw = (b"\0" + bytes(PICTURE * 4)) * PICTURE
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", PICTURE, PICTURE, 8, 6, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def add(folder, model, z):
    """Writes the part into a model's folder and adds it to the model's description; z: the square's middle along the handle."""
    rows = place(_triangles("%s/%s" % (folder, model["components"]["body"]["filename"])), z)
    out = ["# made by statusmesh.py", "mtllib status.mtl", "o status"]
    for j, row in enumerate(rows):
        for i, p in enumerate(row):
            out += ["v %.6f %.6f %.6f" % p, "vt %.4f %.4f" % (i / STEPS, 1 - j / STEPS), "vn 0 1 0"]
    out.append("usemtl status")
    n = STEPS + 1
    for j in range(STEPS):
        for i in range(STEPS):
            a = j * n + i + 1
            for t in ((a, a + n, a + 1), (a + 1, a + n, a + n + 1)):  # anticlockwise seen from above
                out.append("f " + " ".join("%d/%d/%d" % (k, k, k) for k in t))
    with open("%s/status.obj" % folder, "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    with open("%s/status.mtl" % folder, "w", encoding="ascii", newline="\n") as f:
        f.write("newmtl status\nillum 4\nKa 0 0 0\nKd 0 0 0\nmap_Kd status.png\n")
    _picture("%s/status.png" % folder)
    middle = rows[STEPS // 2][STEPS // 2]
    model["components"]["status"] = {
        "filename": "status.obj", "component_local": {"origin": [round(v, 6) for v in middle], "rotate_xyz": [90.0, 0.0, 0.0]},
        "visibility": {"default": False}}  # not drawn with the model, only where SteamVR asks for it
